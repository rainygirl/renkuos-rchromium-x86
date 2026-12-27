# Chromium 114: passkeys (-38)

rchromium_x86 114.0.5735.199-38, 2026-12-27. The same design as the arm64
port's passkeys (its docs/history/2026-12-passkeys.md), written again against
the 114 WebAuthn API, and with the private keys encrypted under the PIN.

## What was wrong

114 has no platform authenticator on Haiku. `isUserVerifyingPlatformAuthenticatorAvailable()`
said false, a request for a discoverable credential failed at once with
NotSupportedError, and a plain `navigator.credentials.create()` waited the
full two minutes with nothing on screen before NotAllowedError. Sites that
offer "Sign in with a passkey" were stuck on that wait.

## What -38 does

- `port/port-shell-passkeys.py` patches five places:
  - `device/fido/fido_discovery_factory.{h,cc}`: a Haiku-only
    `set_haiku_platform_discovery()`; `kInternal` asks it for a discovery.
    114 has no `CreatePlatformDiscoveries()` hook in the delegate, so the
    factory needs one.
  - `authenticator_common_impl.cc`: `isUVPAA` is true on Haiku.
  - `authenticator_request_client_delegate.cc`: resident keys are supported
    on Haiku.
  - `content/shell`: `ShellContentBrowserClient::GetWebAuthenticationRequestDelegate()`
    returns a `HaikuPasskeyRequestDelegate`; BUILD.gn gains the files and
    `//components/cbor`, `//crypto`, `//device/fido`, `//third_party/boringssl`.
- `files/content/shell/browser/haiku_passkeys.{h,cc}`: the delegate, a
  `FidoDiscoveryBase` and a `FidoAuthenticator` (platform attachment,
  resident keys, internal UV, ES256 only, "none" attestation, zero AAGUID).
  The delegate installs the discovery from `ConfigureCable()`, which 114 calls
  once per request before discovery starts. When no authenticator was added,
  or the page asks for a cross-platform one, the request is cancelled at once
  from `OnTransportAvailabilityEnumerated()`, so nothing waits for the timeout.
- `files/haiku_port/ozone/haiku_passkeys_beapi.cc` (in `beapi_views`, which
  has RTTI): BKeyStore access, the modal dialogs, and the Passkeys window
  (Menu > Passkeys...: list, Delete..., Change PIN..., Forget PIN and all
  passkeys...). Korean or English from the Locale preferences.

## Storage

- KeyStore keyring "R Chromium passkeys" (same name as arm64; the record
  format is not compatible and need not be).
- The PIN record ("rchromium-passkey-pin 2") holds a 16-byte salt and a check
  value: master = PBKDF2-HMAC-SHA256(PIN, salt, 100000), check =
  HKDF(master, "rchromium-passkey pin check"). The key-wrapping key is
  HKDF(master, "rchromium-passkey key wrap") and is never stored.
- Each passkey record ("rchromium-passkey 2") holds rp id, rp name, user id,
  name, display name, credential id, created time, a 12-byte nonce and the
  PKCS#8 private key sealed with AES-256-GCM; the associated data is
  rp id || 0 || credential id, so a record cannot be moved to another site.
  The key is opened only after the PIN is checked.
- Five wrong PINs lock it for five minutes (file "Passkey PIN lock" in the
  profile folder); each further wrong PIN after the lock locks it again.
- Change PIN asks the current PIN, then the new one twice, seals every
  passkey again under the new PIN, and writes the new PIN record last.

## Tested (QEMU, x86_gcc2, -38 over -37)

- -37: isUVPAA false; rk create NotSupportedError; plain create hangs 120 s.
- -38: isUVPAA true; first create asks a PIN twice (mismatch refused); create
  and get on a local page with the signature checked by WebCrypto; two
  accounts on one site give an account list; wrong PIN says how many tries
  are left; five wrong lock it, and the next request shows the lock notice;
  Cancel and Escape give NotAllowedError at once; abort gives AbortError;
  cross-platform and ES384-only fail in about 40 ms; github.com's "Sign in
  with a passkey" with no passkey shows "No passkey" and the site says
  Authentication failed; webauthn.io register and authenticate with user
  verification required; Change PIN, then a restart, then sign-in with the
  new PIN (the old one is refused); no PKCS#8 bytes in the keystore file;
  typing, Alt+C and Alt+V in password fields still work.

## Limits

- Haiku's keystore_server keeps its file unencrypted; only the private key
  is sealed. Site names and user names are readable.
- A crash in the middle of Change PIN can leave some passkeys sealed under
  the old PIN; signing in with them then shows "Passkey unreadable", and they have to be
  deleted.
- No conditional (autofill) passkey UI; such requests are left to the page.
- keystore_server asks once per action (list, add, remove) until "Allow
  always" is chosen.
