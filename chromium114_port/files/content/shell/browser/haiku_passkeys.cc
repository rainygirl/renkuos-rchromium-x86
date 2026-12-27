// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "content/shell/browser/haiku_passkeys.h"

#include <stdint.h>

#include <algorithm>
#include <array>
#include <string>
#include <utility>
#include <vector>

#include "base/containers/span.h"
#include "base/files/file_util.h"
#include "base/functional/bind.h"
#include "base/location.h"
#include "base/logging.h"
#include "base/no_destructor.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_split.h"
#include "base/strings/string_util.h"
#include "base/task/sequenced_task_runner.h"
#include "base/task/thread_pool.h"
#include "base/time/time.h"
#include "crypto/aead.h"
#include "crypto/ec_private_key.h"
#include "crypto/ec_signature_creator.h"
#include "crypto/hkdf.h"
#include "crypto/random.h"
#include "crypto/secure_util.h"
#include "crypto/sha2.h"
#include "device/fido/attestation_object.h"
#include "device/fido/attestation_statement.h"
#include "device/fido/attested_credential_data.h"
#include "device/fido/authenticator_data.h"
#include "device/fido/authenticator_get_assertion_response.h"
#include "device/fido/authenticator_make_credential_response.h"
#include "device/fido/authenticator_supported_options.h"
#include "device/fido/ctap_get_assertion_request.h"
#include "device/fido/ctap_make_credential_request.h"
#include "device/fido/discoverable_credential_metadata.h"
#include "device/fido/fido_authenticator.h"
#include "device/fido/fido_constants.h"
#include "device/fido/fido_discovery_base.h"
#include "device/fido/fido_discovery_factory.h"
#include "device/fido/fido_transport_protocol.h"
#include "device/fido/fido_types.h"
#include "device/fido/p256_public_key.h"
#include "device/fido/public_key.h"
#include "device/fido/public_key_credential_descriptor.h"
#include "device/fido/public_key_credential_user_entity.h"
#include "haiku_port/ozone/haiku_passkeys_bridge.h"
#include "third_party/boringssl/src/include/openssl/evp.h"

namespace content {

namespace {

using device::CtapDeviceResponseCode;
using Kind = ui::HaikuPasskeyPrompt::Kind;

constexpr char kAuthenticatorId[] = "RChromiumPasskeys";

// KeyStore identifiers in ui::kHaikuPasskeyKeyring. The Passkeys window
// (haiku_passkeys_beapi.cc, RecordField()) reads the same records for the
// site and account names, which are not encrypted.
constexpr char kPinIdentifier[] = "pin";
constexpr char kPasskeyPrefix[] = "passkey-";
// Version 2: the private key is wrapped (the 154 port's version 1 kept it in
// the clear). Records of another version are left alone.
constexpr char kPasskeyMagic[] = "rchromium-passkey 2";
constexpr char kPinMagic[] = "rchromium-passkey-pin 2";

constexpr int kMinPinLength = 4;
// Wrong PINs in a row before the PIN locks, and for how long it locks. Once
// locked, each further wrong PIN locks it again.
constexpr int kPinTries = 5;
constexpr base::TimeDelta kPinLockTime = base::Minutes(5);
constexpr uint32_t kPinIterations = 100000;
constexpr size_t kPinSaltLength = 16;
constexpr size_t kKeyLength = 32;
constexpr size_t kNonceLength = 12;
// HKDF labels: one PBKDF2 run gives both the value that checks the PIN and
// the key that wraps the private keys, and neither tells anything about the
// other.
constexpr char kCheckInfo[] = "rchromium-passkey pin check";
constexpr char kWrapInfo[] = "rchromium-passkey key wrap";
// The wrong-PIN count lives in the profile, not in the KeyStore: it changes
// on every wrong PIN, and each KeyStore write would be one more "remove a
// key" permission for keystore_server to ask about.
constexpr base::FilePath::CharType kLockFileName[] =
    FILE_PATH_LITERAL("Passkey PIN lock");

constexpr size_t kCredentialIdLength = 32;
// No attestation is given, so no AAGUID either.
constexpr std::array<uint8_t, device::kAaguidLength> kAaguid = {};
constexpr int32_t kEs256 =
    static_cast<int32_t>(device::CoseAlgorithmIdentifier::kEs256);
constexpr int32_t kAlgorithms[] = {kEs256};

void Wipe(std::vector<uint8_t>& v) {
  std::fill(v.begin(), v.end(), 0);
}

void Wipe(std::string& s) {
  std::fill(s.begin(), s.end(), '\0');
}

// ---- Records

// A wrapped key, as kept: its private key is only ever in the clear in
// memory, after the PIN, for as long as one signature takes.
struct Passkey {
  std::string rp_id;
  std::string rp_name;
  std::vector<uint8_t> user_id;
  std::string user_name;
  std::string display_name;
  std::vector<uint8_t> credential_id;
  std::vector<uint8_t> nonce;
  std::vector<uint8_t> wrapped;  // AES-256-GCM of the PKCS#8 PrivateKeyInfo
  int64_t created = 0;

  std::string Identifier() const {
    return kPasskeyPrefix + base::HexEncode(credential_id);
  }
  std::string Label() const {
    if (!user_name.empty()) {
      return display_name.empty() || display_name == user_name
                 ? user_name
                 : display_name + " (" + user_name + ")";
    }
    return display_name.empty() ? std::string("?") : display_name;
  }
  // The associated data of the wrap: the key belongs to this site and this
  // credential, and a wrapped key copied into another record will not open.
  std::vector<uint8_t> AssociatedData() const {
    std::vector<uint8_t> ad(rp_id.begin(), rp_id.end());
    ad.push_back(0);
    ad.insert(ad.end(), credential_id.begin(), credential_id.end());
    return ad;
  }
};

struct PinRecord {
  std::vector<uint8_t> salt;
  uint32_t iterations = kPinIterations;
  std::vector<uint8_t> check;
};

using Fields = std::vector<std::pair<std::string, std::string>>;

// "magic\nkey=hex\n...": simple enough for the Passkeys window to read
// without a parser.
std::vector<uint8_t> Serialize(const char* magic, const Fields& fields) {
  std::string text = std::string(magic) + "\n";
  for (const auto& field : fields) {
    text += field.first + "=" +
            base::HexEncode(field.second.data(), field.second.size()) + "\n";
  }
  return std::vector<uint8_t>(text.begin(), text.end());
}

absl::optional<Fields> Parse(const char* magic,
                             const std::vector<uint8_t>& data) {
  const std::string text(data.begin(), data.end());
  std::vector<std::string> lines = base::SplitString(
      text, "\n", base::TRIM_WHITESPACE, base::SPLIT_WANT_NONEMPTY);
  if (lines.empty() || lines[0] != magic) {
    return absl::nullopt;
  }
  Fields fields;
  for (size_t i = 1; i < lines.size(); ++i) {
    const size_t equals = lines[i].find('=');
    if (equals == std::string::npos) {
      return absl::nullopt;
    }
    std::string value;
    if (!base::HexStringToString(lines[i].substr(equals + 1), &value)) {
      return absl::nullopt;
    }
    fields.emplace_back(lines[i].substr(0, equals), std::move(value));
  }
  return fields;
}

std::string Field(const Fields& fields, const char* name) {
  for (const auto& field : fields) {
    if (field.first == name) {
      return field.second;
    }
  }
  return std::string();
}

std::vector<uint8_t> Bytes(const std::string& s) {
  return std::vector<uint8_t>(s.begin(), s.end());
}

std::string String(const std::vector<uint8_t>& v) {
  return std::string(v.begin(), v.end());
}

std::vector<uint8_t> SerializePasskey(const Passkey& passkey) {
  return Serialize(kPasskeyMagic,
                   {{"rp", passkey.rp_id},
                    {"rpname", passkey.rp_name},
                    {"user", String(passkey.user_id)},
                    {"name", passkey.user_name},
                    {"display", passkey.display_name},
                    {"cred", String(passkey.credential_id)},
                    {"nonce", String(passkey.nonce)},
                    {"wrapped", String(passkey.wrapped)},
                    {"created", base::NumberToString(passkey.created)}});
}

absl::optional<Passkey> ParsePasskey(const std::vector<uint8_t>& data) {
  absl::optional<Fields> fields = Parse(kPasskeyMagic, data);
  if (!fields) {
    return absl::nullopt;
  }
  Passkey passkey;
  passkey.rp_id = Field(*fields, "rp");
  passkey.rp_name = Field(*fields, "rpname");
  passkey.user_id = Bytes(Field(*fields, "user"));
  passkey.user_name = Field(*fields, "name");
  passkey.display_name = Field(*fields, "display");
  passkey.credential_id = Bytes(Field(*fields, "cred"));
  passkey.nonce = Bytes(Field(*fields, "nonce"));
  passkey.wrapped = Bytes(Field(*fields, "wrapped"));
  base::StringToInt64(Field(*fields, "created"), &passkey.created);
  if (passkey.rp_id.empty() || passkey.credential_id.empty() ||
      passkey.nonce.size() != kNonceLength || passkey.wrapped.empty()) {
    return absl::nullopt;
  }
  return passkey;
}

std::vector<uint8_t> SerializePin(const PinRecord& pin) {
  return Serialize(kPinMagic,
                   {{"salt", String(pin.salt)},
                    {"iterations", base::NumberToString(pin.iterations)},
                    {"check", String(pin.check)}});
}

absl::optional<PinRecord> ParsePin(const std::vector<uint8_t>& data) {
  absl::optional<Fields> fields = Parse(kPinMagic, data);
  if (!fields) {
    return absl::nullopt;
  }
  PinRecord pin;
  pin.salt = Bytes(Field(*fields, "salt"));
  pin.check = Bytes(Field(*fields, "check"));
  unsigned iterations = 0;
  if (!base::StringToUint(Field(*fields, "iterations"), &iterations) ||
      iterations == 0 || pin.salt.empty() || pin.check.size() != kKeyLength) {
    return absl::nullopt;
  }
  pin.iterations = iterations;
  return pin;
}

// ---- The PIN and the keys it opens

struct PinKeys {
  std::vector<uint8_t> check;  // compared with PinRecord::check
  std::vector<uint8_t> kek;    // wraps the private keys
};

PinKeys DerivePinKeys(const std::string& pin,
                      const std::vector<uint8_t>& salt,
                      uint32_t iterations) {
  std::vector<uint8_t> master(kKeyLength);
  PKCS5_PBKDF2_HMAC(pin.data(), pin.size(), salt.data(), salt.size(),
                    iterations, EVP_sha256(), master.size(), master.data());
  PinKeys keys;
  keys.check = crypto::HkdfSha256(
      master, base::span<const uint8_t>(),
      base::as_bytes(base::make_span(kCheckInfo, sizeof(kCheckInfo) - 1)),
      kKeyLength);
  keys.kek = crypto::HkdfSha256(
      master, base::span<const uint8_t>(),
      base::as_bytes(base::make_span(kWrapInfo, sizeof(kWrapInfo) - 1)),
      kKeyLength);
  Wipe(master);
  return keys;
}

// Wraps `private_key` (PKCS#8) into `passkey`, under `kek`, with a new nonce.
void WrapKey(const std::vector<uint8_t>& kek,
             const std::vector<uint8_t>& private_key,
             Passkey* passkey) {
  crypto::Aead aead(crypto::Aead::AES_256_GCM);
  aead.Init(kek);
  passkey->nonce.resize(kNonceLength);
  crypto::RandBytes(passkey->nonce);
  passkey->wrapped =
      aead.Seal(private_key, passkey->nonce, passkey->AssociatedData());
}

// The PKCS#8 key of `passkey`, or nothing if `kek` does not open it.
absl::optional<std::vector<uint8_t>> UnwrapKey(const std::vector<uint8_t>& kek,
                                               const Passkey& passkey) {
  crypto::Aead aead(crypto::Aead::AES_256_GCM);
  aead.Init(kek);
  return aead.Open(passkey.wrapped, passkey.nonce, passkey.AssociatedData());
}

// ---- Blocking work, on one sequence so KeyStore writes never interleave.

scoped_refptr<base::SequencedTaskRunner> StoreTaskRunner() {
  static base::NoDestructor<scoped_refptr<base::SequencedTaskRunner>> runner(
      base::ThreadPool::CreateSequencedTaskRunner(
          {base::MayBlock(), base::TaskPriority::USER_BLOCKING,
           base::TaskShutdownBehavior::CONTINUE_ON_SHUTDOWN}));
  return *runner;
}

struct Snapshot {
  ui::HaikuKeyStoreResult result = ui::HaikuKeyStoreResult::kFailed;
  std::vector<Passkey> passkeys;
  absl::optional<PinRecord> pin;
};

Snapshot ReadStore() {
  Snapshot snapshot;
  std::vector<ui::HaikuKeyStoreEntry> entries;
  snapshot.result =
      ui::HaikuKeyStoreReadAll(ui::kHaikuPasskeyKeyring, &entries);
  for (auto& entry : entries) {
    if (entry.identifier == kPinIdentifier) {
      snapshot.pin = ParsePin(entry.data);
    } else if (base::StartsWith(entry.identifier, kPasskeyPrefix,
                                base::CompareCase::SENSITIVE)) {
      if (absl::optional<Passkey> passkey = ParsePasskey(entry.data)) {
        snapshot.passkeys.push_back(std::move(*passkey));
      }
    }
  }
  return snapshot;
}

struct LockState {
  int failures = 0;
  base::Time locked_until;
};

LockState ReadLockState(const base::FilePath& file) {
  LockState state;
  std::string text;
  if (!base::ReadFileToString(file, &text)) {
    return state;
  }
  std::vector<std::string> parts = base::SplitString(
      text, " ", base::TRIM_WHITESPACE, base::SPLIT_WANT_NONEMPTY);
  int64_t until = 0;
  if (parts.size() == 2 && base::StringToInt(parts[0], &state.failures) &&
      base::StringToInt64(parts[1], &until)) {
    state.locked_until =
        until > 0 ? base::Time::FromDoubleT(static_cast<double>(until))
                  : base::Time();
  }
  return state;
}

void WriteLockState(const base::FilePath& file, const LockState& state) {
  if (state.failures == 0 && state.locked_until.is_null()) {
    base::DeleteFile(file);
    return;
  }
  const int64_t until =
      state.locked_until.is_null()
          ? 0
          : static_cast<int64_t>(state.locked_until.ToDoubleT());
  base::WriteFile(file, base::NumberToString(state.failures) + " " +
                            base::NumberToString(until) + "\n");
}

int MinutesLeft(base::Time until) {
  const base::TimeDelta left = until - base::Time::Now();
  return std::max(1, static_cast<int>(left.InSecondsF() / 60.0 + 0.999));
}

// 0 when the PIN may be tried, else the minutes it stays locked.
int LockedMinutes(const base::FilePath& file) {
  const LockState state = ReadLockState(file);
  if (!state.locked_until.is_null() && state.locked_until > base::Time::Now()) {
    return MinutesLeft(state.locked_until);
  }
  return 0;
}

struct VerifyResult {
  bool ok = false;
  int tries_left = 0;
  int locked_minutes = 0;
  std::vector<uint8_t> kek;  // when ok
};

VerifyResult VerifyPin(const base::FilePath& lock_file,
                       const PinRecord& record,
                       std::string pin) {
  VerifyResult result;
  LockState state = ReadLockState(lock_file);
  const base::Time now = base::Time::Now();
  if (!state.locked_until.is_null() && state.locked_until > now) {
    Wipe(pin);
    result.locked_minutes = MinutesLeft(state.locked_until);
    return result;
  }
  PinKeys keys = DerivePinKeys(pin, record.salt, record.iterations);
  Wipe(pin);
  if (keys.check.size() == record.check.size() &&
      crypto::SecureMemEqual(keys.check.data(), record.check.data(),
                             keys.check.size())) {
    WriteLockState(lock_file, LockState());
    result.ok = true;
    result.kek = std::move(keys.kek);
    return result;
  }
  Wipe(keys.kek);
  state.failures++;
  if (state.failures >= kPinTries) {
    // One more wrong PIN after the lock runs out locks it again.
    state.failures = kPinTries - 1;
    state.locked_until = now + kPinLockTime;
    result.locked_minutes = MinutesLeft(state.locked_until);
  } else {
    state.locked_until = base::Time();
  }
  result.tries_left = kPinTries - state.failures;
  WriteLockState(lock_file, state);
  return result;
}

// A new PIN record for `pin` and the key it wraps with.
std::pair<PinRecord, std::vector<uint8_t>> NewPin(std::string pin) {
  PinRecord record;
  record.salt.resize(kPinSaltLength);
  crypto::RandBytes(record.salt);
  record.iterations = kPinIterations;
  PinKeys keys = DerivePinKeys(pin, record.salt, record.iterations);
  Wipe(pin);
  record.check = std::move(keys.check);
  return {std::move(record), std::move(keys.kek)};
}

ui::HaikuKeyStoreResult WritePin(const base::FilePath& lock_file,
                                 const PinRecord& record) {
  const ui::HaikuKeyStoreResult result = ui::HaikuKeyStoreAdd(
      ui::kHaikuPasskeyKeyring, ui::HaikuKeyPurpose::kGeneric, kPinIdentifier,
      std::string(), SerializePin(record));
  if (result == ui::HaikuKeyStoreResult::kOk) {
    WriteLockState(lock_file, LockState());
  }
  return result;
}

struct SetPinResult {
  ui::HaikuKeyStoreResult result = ui::HaikuKeyStoreResult::kFailed;
  std::vector<uint8_t> kek;
};

SetPinResult SetPin(const base::FilePath& lock_file, std::string pin) {
  auto [record, kek] = NewPin(std::move(pin));
  SetPinResult result;
  result.result = WritePin(lock_file, record);
  if (result.result == ui::HaikuKeyStoreResult::kOk) {
    result.kek = std::move(kek);
  } else {
    Wipe(kek);
  }
  return result;
}

// Saves `passkey`, after removing any other passkey of the same site for the
// same user: a site registering a user again replaces the old credential.
ui::HaikuKeyStoreResult SavePasskey(Passkey passkey,
                                    std::vector<std::string> replaced) {
  ui::HaikuKeyStoreResult result = ui::HaikuKeyStoreAdd(
      ui::kHaikuPasskeyKeyring, ui::HaikuKeyPurpose::kWeb,
      passkey.Identifier(), passkey.rp_id, SerializePasskey(passkey));
  if (result != ui::HaikuKeyStoreResult::kOk) {
    return result;
  }
  for (const std::string& identifier : replaced) {
    ui::HaikuKeyStoreRemove(ui::kHaikuPasskeyKeyring, identifier);
  }
  return result;
}

Kind NoticeFor(ui::HaikuKeyStoreResult result) {
  return result == ui::HaikuKeyStoreResult::kDenied ? Kind::kDenied
                                                    : Kind::kFailed;
}

// Shows a prompt and keeps its id, so that it can be closed when the request
// goes away; `ClosePrompt()` closes it without an answer.
class PromptOwner {
 public:
  ~PromptOwner() { Close(); }

  void Show(const ui::HaikuPasskeyPrompt& prompt,
            ui::HaikuPasskeyPromptCallback callback) {
    Close();
    id_ = ui::HaikuPasskeyPromptShow(prompt, std::move(callback));
  }
  // The prompt answered: it is gone by itself.
  void Answered() { id_ = 0; }
  void Close() {
    if (id_ != 0) {
      ui::HaikuPasskeyPromptClose(id_);
      id_ = 0;
    }
  }

 private:
  int id_ = 0;
};

// ---- The authenticator

class HaikuPasskeyAuthenticator : public device::FidoAuthenticator {
 public:
  explicit HaikuPasskeyAuthenticator(const base::FilePath& profile_dir)
      : lock_file_(profile_dir.Append(kLockFileName)) {
    options_.is_platform_device =
        device::AuthenticatorSupportedOptions::PlatformDevice::kYes;
    options_.supports_resident_key = true;
    options_.supports_user_presence = true;
    options_.user_verification_availability =
        device::AuthenticatorSupportedOptions::UserVerificationAvailability::
            kSupportedAndConfigured;
  }

  ~HaikuPasskeyAuthenticator() override { ClearRequest(); }

  // device::FidoAuthenticator:
  void InitializeAuthenticator(base::OnceClosure callback) override {
    base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE, std::move(callback));
  }

  absl::optional<base::span<const int32_t>> GetAlgorithms() override {
    return base::span<const int32_t>(kAlgorithms);
  }

  PINUVDisposition PINUVDispositionForMakeCredential(
      const device::CtapMakeCredentialRequest& request,
      const device::FidoRequestHandlerBase::Observer* observer) override {
    return PINUVDisposition::kNoTokenInternalUV;
  }

  PINUVDisposition PINUVDispositionForGetAssertion(
      const device::CtapGetAssertionRequest& request,
      const device::FidoRequestHandlerBase::Observer* observer) override {
    return PINUVDisposition::kNoTokenInternalUV;
  }

  // Requests this authenticator cannot serve end with GetTouch() and an
  // error; there is no touch to wait for.
  void GetTouch(base::OnceCallback<void()> callback) override {
    base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE, std::move(callback));
  }

  void MakeCredential(device::CtapMakeCredentialRequest request,
                      device::MakeCredentialOptions options,
                      MakeCredentialCallback callback) override {
    ClearRequest();
    make_request_ = std::move(request);
    make_callback_ = std::move(callback);
    ReadStoreThen(base::BindOnce(&HaikuPasskeyAuthenticator::OnMakeStore,
                                 weak_factory_.GetWeakPtr()));
  }

  void GetAssertion(device::CtapGetAssertionRequest request,
                    device::CtapGetAssertionOptions options,
                    GetAssertionCallback callback) override {
    ClearRequest();
    get_request_ = std::move(request);
    get_callback_ = std::move(callback);
    ReadStoreThen(base::BindOnce(&HaikuPasskeyAuthenticator::OnGetStore,
                                 weak_factory_.GetWeakPtr()));
  }

  void GetPlatformCredentialInfoForRequest(
      const device::CtapGetAssertionRequest& request,
      const device::CtapGetAssertionOptions& options,
      GetPlatformCredentialInfoForRequestCallback callback) override {
    StoreTaskRunner()->PostTaskAndReplyWithResult(
        FROM_HERE, base::BindOnce(&ReadStore),
        base::BindOnce(
            [](device::CtapGetAssertionRequest request,
               GetPlatformCredentialInfoForRequestCallback callback,
               Snapshot snapshot) {
              std::vector<device::DiscoverableCredentialMetadata> creds;
              for (const Passkey& passkey :
                   Matching(snapshot.passkeys, request)) {
                creds.emplace_back(
                    device::AuthenticatorType::kOther, passkey.rp_id,
                    passkey.credential_id,
                    device::PublicKeyCredentialUserEntity(
                        passkey.user_id,
                        passkey.user_name.empty()
                            ? absl::nullopt
                            : absl::optional<std::string>(passkey.user_name),
                        passkey.display_name.empty()
                            ? absl::nullopt
                            : absl::optional<std::string>(
                                  passkey.display_name)));
              }
              const bool any = !creds.empty();
              std::move(callback).Run(
                  std::move(creds),
                  any ? device::FidoRequestHandlerBase::RecognizedCredential::
                            kHasRecognizedCredential
                      : device::FidoRequestHandlerBase::RecognizedCredential::
                            kNoRecognizedCredential);
            },
            request, std::move(callback)));
  }

  void Cancel() override {
    weak_factory_.InvalidateWeakPtrs();
    ClearRequest();
  }

  std::string GetId() const override { return kAuthenticatorId; }
  std::string GetDisplayName() const override { return "R Chromium"; }
  const device::AuthenticatorSupportedOptions& Options() const override {
    return options_;
  }
  absl::optional<device::FidoTransportProtocol> AuthenticatorTransport()
      const override {
    return device::FidoTransportProtocol::kInternal;
  }
  base::WeakPtr<FidoAuthenticator> GetWeakPtr() override {
    return self_factory_.GetWeakPtr();
  }

 private:
  static std::vector<Passkey> Matching(
      const std::vector<Passkey>& passkeys,
      const device::CtapGetAssertionRequest& request) {
    std::vector<Passkey> out;
    for (const Passkey& passkey : passkeys) {
      if (passkey.rp_id != request.rp_id) {
        continue;
      }
      if (!request.allow_list.empty() &&
          std::none_of(request.allow_list.begin(), request.allow_list.end(),
                       [&](const device::PublicKeyCredentialDescriptor& d) {
                         return d.id == passkey.credential_id;
                       })) {
        continue;
      }
      out.push_back(passkey);
    }
    // Newest first.
    std::sort(out.begin(), out.end(), [](const Passkey& a, const Passkey& b) {
      return a.created > b.created;
    });
    return out;
  }

  void ClearRequest() {
    prompt_.Close();
    make_request_.reset();
    make_callback_.Reset();
    replaced_.clear();
    get_request_.reset();
    get_callback_.Reset();
    candidates_.clear();
    pin_.reset();
  }

  void ReadStoreThen(base::OnceCallback<void(Snapshot)> next) {
    StoreTaskRunner()->PostTaskAndReplyWithResult(
        FROM_HERE, base::BindOnce(&ReadStore), std::move(next));
  }

  const std::string& RpId() const {
    return make_request_ ? make_request_->rp.id : get_request_->rp_id;
  }

  // Ends the request with an error: NotAllowedError unless `status` says
  // otherwise. kCtap2ErrOperationDenied is what the request handlers read as
  // the user saying no; most other codes they would drop silently and the
  // request would hang again.
  void Fail(CtapDeviceResponseCode status =
                CtapDeviceResponseCode::kCtap2ErrOperationDenied) {
    prompt_.Close();
    if (make_callback_) {
      auto callback = std::move(make_callback_);
      ClearRequest();
      std::move(callback).Run(status, absl::nullopt);
    } else if (get_callback_) {
      auto callback = std::move(get_callback_);
      ClearRequest();
      std::move(callback).Run(status, {});
    }
  }

  void ShowPrompt(const ui::HaikuPasskeyPrompt& prompt,
                  ui::HaikuPasskeyPromptCallback callback) {
    prompt_.Show(prompt, std::move(callback));
  }

  // A notice with only OK; then the request fails with `status`.
  void NoticeThenFail(Kind kind,
                      int minutes = 0,
                      CtapDeviceResponseCode status =
                          CtapDeviceResponseCode::kCtap2ErrOperationDenied) {
    ui::HaikuPasskeyPrompt prompt;
    prompt.kind = kind;
    prompt.rp_id = RpId();
    prompt.minutes = minutes;
    ShowPrompt(prompt,
               base::BindOnce(
                   [](base::WeakPtr<HaikuPasskeyAuthenticator> self,
                      CtapDeviceResponseCode status, bool, std::string, int) {
                     if (self) {
                       self->prompt_.Answered();
                       self->Fail(status);
                     }
                   },
                   weak_factory_.GetWeakPtr(), status));
  }

  // ---- create()

  void OnMakeStore(Snapshot snapshot) {
    if (!make_callback_) {
      return;
    }
    if (snapshot.result != ui::HaikuKeyStoreResult::kOk) {
      NoticeThenFail(NoticeFor(snapshot.result));
      return;
    }
    const device::CtapMakeCredentialRequest& request = *make_request_;
    const auto& params =
        request.public_key_credential_params.public_key_credential_params();
    if (std::none_of(params.begin(), params.end(), [](const auto& p) {
          return p.type == device::CredentialType::kPublicKey &&
                 p.algorithm == kEs256;
        })) {
      Fail(CtapDeviceResponseCode::kCtap2ErrUnsupportedAlgorithm);
      return;
    }
    for (const Passkey& passkey : snapshot.passkeys) {
      if (passkey.rp_id != request.rp.id) {
        continue;
      }
      if (std::any_of(request.exclude_list.begin(), request.exclude_list.end(),
                      [&](const device::PublicKeyCredentialDescriptor& d) {
                        return d.id == passkey.credential_id;
                      })) {
        NoticeThenFail(Kind::kExcluded, 0,
                       CtapDeviceResponseCode::kCtap2ErrCredentialExcluded);
        return;
      }
      if (passkey.user_id == request.user.id) {
        replaced_.push_back(passkey.Identifier());
      }
    }
    if (!snapshot.pin) {
      AskNewPin();
      return;
    }
    pin_ = std::move(snapshot.pin);
    AskPin(/*wrong_pin=*/false, 0);
  }

  void AskNewPin() {
    ui::HaikuPasskeyPrompt prompt;
    prompt.kind = Kind::kSetPin;
    prompt.rp_id = RpId();
    prompt.min_pin_length = kMinPinLength;
    ShowPrompt(prompt, base::BindOnce(&HaikuPasskeyAuthenticator::OnNewPin,
                                      weak_factory_.GetWeakPtr()));
  }

  void OnNewPin(bool accepted, std::string pin, int) {
    prompt_.Answered();
    if (!accepted) {
      Fail();
      return;
    }
    StoreTaskRunner()->PostTaskAndReplyWithResult(
        FROM_HERE, base::BindOnce(&SetPin, lock_file_, std::move(pin)),
        base::BindOnce(&HaikuPasskeyAuthenticator::OnPinSet,
                       weak_factory_.GetWeakPtr()));
  }

  void OnPinSet(SetPinResult result) {
    if (result.result != ui::HaikuKeyStoreResult::kOk) {
      NoticeThenFail(NoticeFor(result.result));
      return;
    }
    // Setting the PIN just now is the user verification.
    CreatePasskey(std::move(result.kek));
  }

  // ---- The PIN, for both create() and get()

  void AskPin(bool wrong_pin, int tries_left) {
    StoreTaskRunner()->PostTaskAndReplyWithResult(
        FROM_HERE, base::BindOnce(&LockedMinutes, lock_file_),
        base::BindOnce(&HaikuPasskeyAuthenticator::AskPinUnlessLocked,
                       weak_factory_.GetWeakPtr(), wrong_pin, tries_left));
  }

  void AskPinUnlessLocked(bool wrong_pin, int tries_left, int locked_minutes) {
    if (locked_minutes > 0) {
      NoticeThenFail(Kind::kLocked, locked_minutes);
      return;
    }
    ui::HaikuPasskeyPrompt prompt;
    prompt.rp_id = RpId();
    prompt.min_pin_length = kMinPinLength;
    prompt.wrong_pin = wrong_pin;
    prompt.tries_left = tries_left;
    if (make_request_) {
      prompt.kind = Kind::kCreate;
      const device::PublicKeyCredentialUserEntity& user = make_request_->user;
      prompt.user_name = user.name.value_or(user.display_name.value_or(""));
    } else {
      prompt.kind = Kind::kGet;
      for (const Passkey& passkey : candidates_) {
        prompt.accounts.push_back(passkey.Label());
      }
    }
    ShowPrompt(prompt, base::BindOnce(&HaikuPasskeyAuthenticator::OnPin,
                                      weak_factory_.GetWeakPtr()));
  }

  void OnPin(bool accepted, std::string pin, int account) {
    prompt_.Answered();
    if (!accepted || !pin_) {
      Fail();
      return;
    }
    StoreTaskRunner()->PostTaskAndReplyWithResult(
        FROM_HERE,
        base::BindOnce(&VerifyPin, lock_file_, *pin_, std::move(pin)),
        base::BindOnce(&HaikuPasskeyAuthenticator::OnPinChecked,
                       weak_factory_.GetWeakPtr(), account));
  }

  void OnPinChecked(int account, VerifyResult result) {
    if (result.ok) {
      if (make_request_) {
        CreatePasskey(std::move(result.kek));
      } else {
        Sign(account, std::move(result.kek));
      }
      return;
    }
    if (result.locked_minutes > 0) {
      NoticeThenFail(Kind::kLocked, result.locked_minutes);
      return;
    }
    AskPinUnlessLocked(/*wrong_pin=*/true, result.tries_left, 0);
  }

  void CreatePasskey(std::vector<uint8_t> kek) {
    const device::CtapMakeCredentialRequest& request = *make_request_;
    std::unique_ptr<crypto::ECPrivateKey> key = crypto::ECPrivateKey::Create();
    std::vector<uint8_t> private_key;
    std::string public_point;
    if (!key || !key->ExportPrivateKey(&private_key) ||
        !key->ExportRawPublicKey(&public_point)) {
      Wipe(kek);
      NoticeThenFail(Kind::kFailed);
      return;
    }
    Passkey passkey;
    passkey.rp_id = request.rp.id;
    passkey.rp_name = request.rp.name.value_or("");
    passkey.user_id = request.user.id;
    passkey.user_name = request.user.name.value_or("");
    passkey.display_name = request.user.display_name.value_or("");
    passkey.credential_id.resize(kCredentialIdLength);
    crypto::RandBytes(passkey.credential_id);
    passkey.created =
        static_cast<int64_t>(base::Time::Now().ToDoubleT());
    WrapKey(kek, private_key, &passkey);
    Wipe(private_key);
    Wipe(kek);

    std::unique_ptr<device::PublicKey> public_key =
        device::P256PublicKey::ParseX962Uncompressed(
            kEs256, base::as_bytes(base::make_span(public_point)));
    if (!public_key) {
      NoticeThenFail(Kind::kFailed);
      return;
    }
    const std::array<uint8_t, device::kCredentialIdLengthLength> id_length = {
        static_cast<uint8_t>((passkey.credential_id.size() >> 8) & 0xff),
        static_cast<uint8_t>(passkey.credential_id.size() & 0xff)};
    device::AttestedCredentialData credential_data(
        kAaguid, id_length, passkey.credential_id, std::move(public_key));
    device::AuthenticatorData authenticator_data(
        crypto::SHA256Hash(base::as_bytes(base::make_span(request.rp.id))),
        /*user_present=*/true, /*user_verified=*/true,
        /*backup_eligible=*/false, /*sign_counter=*/0,
        std::move(credential_data), absl::nullopt);
    device::AuthenticatorMakeCredentialResponse response(
        device::FidoTransportProtocol::kInternal,
        device::AttestationObject(
            std::move(authenticator_data),
            std::make_unique<device::NoneAttestationStatement>()));
    response.transports.emplace();
    response.transports->insert(device::FidoTransportProtocol::kInternal);
    response.is_resident_key = true;

    StoreTaskRunner()->PostTaskAndReplyWithResult(
        FROM_HERE,
        base::BindOnce(&SavePasskey, std::move(passkey), std::move(replaced_)),
        base::BindOnce(&HaikuPasskeyAuthenticator::OnSaved,
                       weak_factory_.GetWeakPtr(), std::move(response)));
  }

  void OnSaved(device::AuthenticatorMakeCredentialResponse response,
               ui::HaikuKeyStoreResult result) {
    if (result != ui::HaikuKeyStoreResult::kOk) {
      NoticeThenFail(NoticeFor(result));
      return;
    }
    auto callback = std::move(make_callback_);
    ClearRequest();
    if (callback) {
      std::move(callback).Run(CtapDeviceResponseCode::kSuccess,
                              std::move(response));
    }
  }

  // ---- get()

  void OnGetStore(Snapshot snapshot) {
    if (!get_callback_) {
      return;
    }
    if (snapshot.result != ui::HaikuKeyStoreResult::kOk) {
      NoticeThenFail(NoticeFor(snapshot.result));
      return;
    }
    candidates_ = Matching(snapshot.passkeys, *get_request_);
    if (candidates_.empty()) {
      NoticeThenFail(Kind::kNoPasskey, 0,
                     CtapDeviceResponseCode::kCtap2ErrNoCredentials);
      return;
    }
    if (!snapshot.pin) {
      // Passkeys without a PIN: the PIN record was removed by something
      // other than the Passkeys window (which deletes both). Their keys are
      // wrapped with the PIN that is gone, so they cannot be used.
      NoticeThenFail(Kind::kFailed);
      return;
    }
    pin_ = std::move(snapshot.pin);
    AskPin(/*wrong_pin=*/false, 0);
  }

  void Sign(int account, std::vector<uint8_t> kek) {
    if (account < 0 || static_cast<size_t>(account) >= candidates_.size()) {
      account = 0;
    }
    const Passkey passkey = candidates_[account];
    const device::CtapGetAssertionRequest& request = *get_request_;
    absl::optional<std::vector<uint8_t>> private_key = UnwrapKey(kek, passkey);
    Wipe(kek);
    if (!private_key) {
      NoticeThenFail(Kind::kUnreadable);
      return;
    }
    std::unique_ptr<crypto::ECPrivateKey> key =
        crypto::ECPrivateKey::CreateFromPrivateKeyInfo(*private_key);
    Wipe(*private_key);
    if (!key) {
      NoticeThenFail(Kind::kFailed);
      return;
    }
    device::AuthenticatorData authenticator_data(
        crypto::SHA256Hash(base::as_bytes(base::make_span(request.rp_id))),
        /*user_present=*/true, /*user_verified=*/true,
        /*backup_eligible=*/false, /*sign_counter=*/0, absl::nullopt,
        absl::nullopt);
    std::vector<uint8_t> signed_data =
        authenticator_data.SerializeToByteArray();
    signed_data.insert(signed_data.end(), request.client_data_hash.begin(),
                       request.client_data_hash.end());
    std::vector<uint8_t> signature;
    if (!crypto::ECSignatureCreator::Create(key.get())
             ->Sign(signed_data, &signature)) {
      NoticeThenFail(Kind::kFailed);
      return;
    }

    device::AuthenticatorGetAssertionResponse response(
        std::move(authenticator_data), std::move(signature));
    response.transport_used = device::FidoTransportProtocol::kInternal;
    response.credential = device::PublicKeyCredentialDescriptor(
        device::CredentialType::kPublicKey, passkey.credential_id);
    response.user_entity = device::PublicKeyCredentialUserEntity(
        passkey.user_id,
        passkey.user_name.empty()
            ? absl::nullopt
            : absl::optional<std::string>(passkey.user_name),
        passkey.display_name.empty()
            ? absl::nullopt
            : absl::optional<std::string>(passkey.display_name));
    response.user_selected = true;

    std::vector<device::AuthenticatorGetAssertionResponse> responses;
    responses.push_back(std::move(response));
    auto callback = std::move(get_callback_);
    ClearRequest();
    std::move(callback).Run(CtapDeviceResponseCode::kSuccess,
                            std::move(responses));
  }

  const base::FilePath lock_file_;
  device::AuthenticatorSupportedOptions options_;
  PromptOwner prompt_;

  absl::optional<device::CtapMakeCredentialRequest> make_request_;
  MakeCredentialCallback make_callback_;
  std::vector<std::string> replaced_;
  absl::optional<device::CtapGetAssertionRequest> get_request_;
  GetAssertionCallback get_callback_;
  std::vector<Passkey> candidates_;
  absl::optional<PinRecord> pin_;

  // Invalidated by Cancel(): replies to work in flight are dropped.
  base::WeakPtrFactory<HaikuPasskeyAuthenticator> weak_factory_{this};
  // For GetWeakPtr(), which outlives a Cancel().
  base::WeakPtrFactory<HaikuPasskeyAuthenticator> self_factory_{this};
};

class HaikuPasskeyDiscovery : public device::FidoDiscoveryBase {
 public:
  explicit HaikuPasskeyDiscovery(const base::FilePath& profile_dir)
      : FidoDiscoveryBase(device::FidoTransportProtocol::kInternal),
        profile_dir_(profile_dir) {}

  // device::FidoDiscoveryBase:
  void Start() override {
    authenticator_ = std::make_unique<HaikuPasskeyAuthenticator>(profile_dir_);
    // DiscoveryStarted must not be called from Start() itself.
    base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE, base::BindOnce(&HaikuPasskeyDiscovery::Started,
                                  weak_factory_.GetWeakPtr()));
  }

 private:
  void Started() {
    if (observer()) {
      observer()->DiscoveryStarted(this, /*success=*/true,
                                   {authenticator_.get()});
    }
  }

  const base::FilePath profile_dir_;
  std::unique_ptr<HaikuPasskeyAuthenticator> authenticator_;
  base::WeakPtrFactory<HaikuPasskeyDiscovery> weak_factory_{this};
};

// ---- Changing the PIN (Menu -> Passkeys... -> Change PIN...)
//
// The current PIN (with the same wrong-PIN lock as a request), then a new
// one twice; then every passkey is unwrapped with the old key and wrapped
// with the new one, and the new PIN record is written last. A passkey the
// old key does not open is left as it is.

struct ChangeResult {
  ui::HaikuKeyStoreResult result = ui::HaikuKeyStoreResult::kFailed;
};

ChangeResult RewrapAll(const base::FilePath& lock_file,
                       std::vector<uint8_t> old_kek,
                       std::string new_pin) {
  ChangeResult out;
  Snapshot snapshot = ReadStore();
  if (snapshot.result != ui::HaikuKeyStoreResult::kOk) {
    Wipe(old_kek);
    Wipe(new_pin);
    out.result = snapshot.result;
    return out;
  }
  auto [record, new_kek] = NewPin(std::move(new_pin));
  for (Passkey& passkey : snapshot.passkeys) {
    absl::optional<std::vector<uint8_t>> key = UnwrapKey(old_kek, passkey);
    if (!key) {
      LOG(WARNING) << "[RCH] passkeys: " << passkey.rp_id
                   << " does not open with the old PIN; left as it is";
      continue;
    }
    WrapKey(new_kek, *key, &passkey);
    Wipe(*key);
    out.result = ui::HaikuKeyStoreAdd(
        ui::kHaikuPasskeyKeyring, ui::HaikuKeyPurpose::kWeb,
        passkey.Identifier(), passkey.rp_id, SerializePasskey(passkey));
    if (out.result != ui::HaikuKeyStoreResult::kOk) {
      Wipe(old_kek);
      Wipe(new_kek);
      return out;
    }
  }
  Wipe(old_kek);
  Wipe(new_kek);
  out.result = WritePin(lock_file, record);
  return out;
}

class PinChanger {
 public:
  static PinChanger& Get() {
    static base::NoDestructor<PinChanger> changer;
    return *changer;
  }

  void Start(const base::FilePath& profile_dir) {
    if (active_) {
      return;
    }
    active_ = true;
    lock_file_ = profile_dir.Append(kLockFileName);
    StoreTaskRunner()->PostTaskAndReplyWithResult(
        FROM_HERE, base::BindOnce(&ReadStore),
        base::BindOnce(&PinChanger::OnStore, weak_factory_.GetWeakPtr()));
  }

 private:
  friend class base::NoDestructor<PinChanger>;
  PinChanger() = default;

  void Done() {
    active_ = false;
    pin_.reset();
    Wipe(old_kek_);
    old_kek_.clear();
  }

  void Notice(Kind kind, int minutes = 0) {
    ui::HaikuPasskeyPrompt prompt;
    prompt.kind = kind;
    prompt.minutes = minutes;
    prompt_.Show(prompt, base::BindOnce(&PinChanger::OnNoticeClosed,
                                        weak_factory_.GetWeakPtr()));
  }

  void OnNoticeClosed(bool, std::string, int) {
    prompt_.Answered();
    Done();
  }

  void OnStore(Snapshot snapshot) {
    if (snapshot.result != ui::HaikuKeyStoreResult::kOk) {
      Notice(NoticeFor(snapshot.result));
      return;
    }
    if (!snapshot.pin) {
      // Nothing to change: the next passkey sets a PIN.
      Notice(Kind::kFailed);
      return;
    }
    pin_ = std::move(snapshot.pin);
    AskCurrent(false, 0);
  }

  void AskCurrent(bool wrong_pin, int tries_left) {
    StoreTaskRunner()->PostTaskAndReplyWithResult(
        FROM_HERE, base::BindOnce(&LockedMinutes, lock_file_),
        base::BindOnce(&PinChanger::AskCurrentUnlessLocked,
                       weak_factory_.GetWeakPtr(), wrong_pin, tries_left));
  }

  void AskCurrentUnlessLocked(bool wrong_pin, int tries_left, int locked) {
    if (locked > 0) {
      Notice(Kind::kLocked, locked);
      return;
    }
    ui::HaikuPasskeyPrompt prompt;
    prompt.kind = Kind::kCurrentPin;
    prompt.min_pin_length = kMinPinLength;
    prompt.wrong_pin = wrong_pin;
    prompt.tries_left = tries_left;
    prompt_.Show(prompt, base::BindOnce(&PinChanger::OnCurrent,
                                        weak_factory_.GetWeakPtr()));
  }

  void OnCurrent(bool accepted, std::string pin, int) {
    prompt_.Answered();
    if (!accepted || !pin_) {
      Wipe(pin);
      Done();
      return;
    }
    StoreTaskRunner()->PostTaskAndReplyWithResult(
        FROM_HERE,
        base::BindOnce(&VerifyPin, lock_file_, *pin_, std::move(pin)),
        base::BindOnce(&PinChanger::OnChecked, weak_factory_.GetWeakPtr()));
  }

  void OnChecked(VerifyResult result) {
    if (!result.ok) {
      if (result.locked_minutes > 0) {
        Notice(Kind::kLocked, result.locked_minutes);
      } else {
        AskCurrentUnlessLocked(true, result.tries_left, 0);
      }
      return;
    }
    old_kek_ = std::move(result.kek);
    ui::HaikuPasskeyPrompt prompt;
    prompt.kind = Kind::kNewPin;
    prompt.min_pin_length = kMinPinLength;
    prompt_.Show(prompt, base::BindOnce(&PinChanger::OnNew,
                                        weak_factory_.GetWeakPtr()));
  }

  void OnNew(bool accepted, std::string pin, int) {
    prompt_.Answered();
    if (!accepted) {
      Wipe(pin);
      Done();
      return;
    }
    std::vector<uint8_t> old_kek = std::move(old_kek_);
    old_kek_.clear();
    StoreTaskRunner()->PostTaskAndReplyWithResult(
        FROM_HERE,
        base::BindOnce(&RewrapAll, lock_file_, std::move(old_kek),
                       std::move(pin)),
        base::BindOnce(&PinChanger::OnRewrapped, weak_factory_.GetWeakPtr()));
  }

  void OnRewrapped(ChangeResult result) {
    Notice(result.result == ui::HaikuKeyStoreResult::kOk
               ? Kind::kPinChanged
               : NoticeFor(result.result));
  }

  bool active_ = false;
  base::FilePath lock_file_;
  absl::optional<PinRecord> pin_;
  std::vector<uint8_t> old_kek_;
  PromptOwner prompt_;
  base::WeakPtrFactory<PinChanger> weak_factory_{this};
};

}  // namespace

HaikuPasskeyRequestDelegate::HaikuPasskeyRequestDelegate(
    const base::FilePath& profile_dir)
    : profile_dir_(profile_dir) {}

HaikuPasskeyRequestDelegate::~HaikuPasskeyRequestDelegate() = default;

void HaikuPasskeyRequestDelegate::RegisterActionCallbacks(
    base::OnceClosure cancel_callback,
    base::RepeatingClosure start_over_callback,
    AccountPreselectedCallback account_preselected_callback,
    device::FidoRequestHandlerBase::RequestCallback request_callback,
    base::RepeatingClosure bluetooth_adapter_power_on_callback) {
  cancel_callback_ = std::move(cancel_callback);
}

void HaikuPasskeyRequestDelegate::SetConditionalRequest(bool is_conditional) {
  conditional_ = is_conditional;
}

void HaikuPasskeyRequestDelegate::ConfigureCable(
    const url::Origin& origin,
    device::FidoRequestType request_type,
    absl::optional<device::ResidentKeyRequirement> resident_key_requirement,
    base::span<const device::CableDiscoveryData> pairings_from_extension,
    device::FidoDiscoveryFactory* fido_discovery_factory) {
  // Conditional requests ("passkey autofill") need a list of passkeys in the
  // page's sign-in field, which this browser does not have, so no dialog pops
  // up for them: they wait until the page aborts them, as in Chrome when no
  // passkey is offered. isConditionalMediationAvailable() says false, so
  // sites ask with a button instead.
  if (conditional_) {
    return;
  }
  const base::FilePath profile_dir = profile_dir_;
  fido_discovery_factory->set_haiku_platform_discovery(base::BindRepeating(
      [](base::FilePath dir) -> std::unique_ptr<device::FidoDiscoveryBase> {
        return std::make_unique<HaikuPasskeyDiscovery>(dir);
      },
      profile_dir));
}

void HaikuPasskeyRequestDelegate::FidoAuthenticatorAdded(
    const device::FidoAuthenticator& authenticator) {
  if (authenticator.GetId() == kAuthenticatorId) {
    authenticator_added_ = true;
  }
}

void HaikuPasskeyRequestDelegate::OnTransportAvailabilityEnumerated(
    device::FidoRequestHandlerBase::TransportAvailabilityInfo data) {
  if (conditional_) {
    return;
  }
  // There are no security keys here (the HID service finds none) and no
  // phones (no Bluetooth), so a request the passkey authenticator does not
  // take would only wait for its timeout. End it now.
  bool served = authenticator_added_;
  if (data.request_type == device::FidoRequestType::kMakeCredential &&
      data.make_credential_attachment ==
          device::AuthenticatorAttachment::kCrossPlatform) {
    served = false;
  }
  if (!served) {
    LOG(WARNING) << "[RCH] passkeys: no authenticator for this request";
    base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE, base::BindOnce(&HaikuPasskeyRequestDelegate::CancelRequest,
                                  weak_factory_.GetWeakPtr()));
  }
}

void HaikuPasskeyRequestDelegate::CancelRequest() {
  if (cancel_callback_) {
    std::move(cancel_callback_).Run();
  }
}

void HaikuPasskeysAttach(const base::FilePath& profile_dir) {
  static bool attached = false;
  if (attached) {
    return;
  }
  attached = true;
  ui::HaikuPasskeysSetChangePinCallback(base::BindRepeating(
      [](base::FilePath dir) { PinChanger::Get().Start(dir); }, profile_dir));
}

}  // namespace content
