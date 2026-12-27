// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CONTENT_SHELL_BROWSER_HAIKU_PASSKEYS_H_
#define CONTENT_SHELL_BROWSER_HAIKU_PASSKEYS_H_

// R Chromium's passkeys: a platform authenticator for WebAuthn on Haiku
// (Chromium 114; the 154 port has the same design in its own file).
//
// Haiku has no platform authenticator and the HID service here finds no
// security keys, so a WebAuthn request had nothing to go to and waited for
// its timeout. This is a built-in one: discoverable ES256 (P-256)
// credentials with "none" attestation, kept in the Haiku KeyStore (keyring
// "R Chromium passkeys"), with user verification by an R Chromium PIN asked
// for in a native dialog each time a passkey is made or used.
//
// The private keys are encrypted at rest: each is wrapped with AES-256-GCM
// under a key derived from the PIN (PBKDF2-HMAC-SHA256, then HKDF), with the
// site and the credential id as associated data, and unwrapped only after
// the PIN has been checked. Changing the PIN (Menu -> Passkeys...) wraps
// every key again. Only a salted check value of the PIN is kept.
//
// Everything runs in the browser process: the renderer never sees a key.

#include <memory>

#include "base/files/file_path.h"
#include "base/functional/callback.h"
#include "base/memory/weak_ptr.h"
#include "content/public/browser/authenticator_request_client_delegate.h"
#include "device/fido/fido_request_handler_base.h"

namespace content {

// One per WebAuthn request (ShellContentBrowserClient hands it out). Adds the
// passkey authenticator to the request, and makes a request that nothing can
// serve fail at once with NotAllowedError instead of waiting for its timeout.
class HaikuPasskeyRequestDelegate : public AuthenticatorRequestClientDelegate {
 public:
  explicit HaikuPasskeyRequestDelegate(const base::FilePath& profile_dir);
  ~HaikuPasskeyRequestDelegate() override;

  HaikuPasskeyRequestDelegate(const HaikuPasskeyRequestDelegate&) = delete;
  HaikuPasskeyRequestDelegate& operator=(const HaikuPasskeyRequestDelegate&) =
      delete;

  // AuthenticatorRequestClientDelegate:
  void RegisterActionCallbacks(
      base::OnceClosure cancel_callback,
      base::RepeatingClosure start_over_callback,
      AccountPreselectedCallback account_preselected_callback,
      device::FidoRequestHandlerBase::RequestCallback request_callback,
      base::RepeatingClosure bluetooth_adapter_power_on_callback) override;
  // Called for every request before its discoveries are made: where the
  // passkey discovery is put into the request's FidoDiscoveryFactory.
  void ConfigureCable(
      const url::Origin& origin,
      device::FidoRequestType request_type,
      absl::optional<device::ResidentKeyRequirement> resident_key_requirement,
      base::span<const device::CableDiscoveryData> pairings_from_extension,
      device::FidoDiscoveryFactory* fido_discovery_factory) override;
  void SetConditionalRequest(bool is_conditional) override;
  void OnTransportAvailabilityEnumerated(
      device::FidoRequestHandlerBase::TransportAvailabilityInfo data) override;
  void FidoAuthenticatorAdded(
      const device::FidoAuthenticator& authenticator) override;

 private:
  void CancelRequest();

  const base::FilePath profile_dir_;
  bool conditional_ = false;
  base::OnceClosure cancel_callback_;
  bool authenticator_added_ = false;
  base::WeakPtrFactory<HaikuPasskeyRequestDelegate> weak_factory_{this};
};

// Lets Menu -> Passkeys... change the PIN of the profile in `profile_dir`.
// UI thread; only the first call counts.
void HaikuPasskeysAttach(const base::FilePath& profile_dir);

}  // namespace content

#endif  // CONTENT_SHELL_BROWSER_HAIKU_PASSKEYS_H_
