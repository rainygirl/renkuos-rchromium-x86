// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef HAIKU_PORT_OZONE_HAIKU_PASSKEYS_BRIDGE_H_
#define HAIKU_PORT_OZONE_HAIKU_PASSKEYS_BRIDGE_H_

// The Haiku half of R Chromium's passkeys, for content_shell's platform
// authenticator (content/shell/browser/haiku_passkeys.cc): the Haiku KeyStore
// and the native dialogs that ask for the R Chromium PIN. Nothing here names
// a BeAPI type; haiku_passkeys_beapi.cc (in the RTTI target, beapi_views)
// implements it. The 154 port splits the same API into a bridge and its shim
// library; here there is no shim library, so it is one file.

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "base/functional/callback.h"

namespace ui {

// ---- KeyStore. Each call blocks until keystore_server answers -- including
// its own "Application keyring access" window, the first time -- so call
// them from a task that may block, never on the UI thread.

enum class HaikuKeyStoreResult {
  kOk,
  kDenied,  // the user disallowed R Chromium's access to the keyring
  kFailed,  // no keystore_server, or another error
};

enum class HaikuKeyPurpose { kGeneric, kWeb };

struct HaikuKeyStoreEntry {
  std::string identifier;
  std::vector<uint8_t> data;
};

// The keyring R Chromium keeps its passkeys and its PIN in (the same name as
// the 154 port's).
extern const char kHaikuPasskeyKeyring[];

// Every key in `keyring`, which is created if it is missing.
HaikuKeyStoreResult HaikuKeyStoreReadAll(
    const std::string& keyring,
    std::vector<HaikuKeyStoreEntry>* entries);
// Adds a key, replacing the one with the same identifier.
HaikuKeyStoreResult HaikuKeyStoreAdd(const std::string& keyring,
                                     HaikuKeyPurpose purpose,
                                     const std::string& identifier,
                                     const std::string& secondary_identifier,
                                     const std::vector<uint8_t>& data);
// Removes the key with this identifier, if there is one.
HaikuKeyStoreResult HaikuKeyStoreRemove(const std::string& keyring,
                                        const std::string& identifier);

// ---- The passkey dialog. UI thread.

struct HaikuPasskeyPrompt {
  enum class Kind {
    kSetPin,      // choose a PIN, entered twice
    kCreate,      // the PIN, to save a passkey for `user_name`
    kGet,         // the PIN, to sign in as one of `accounts`
    kNoPasskey,   // notice: no passkey for `rp_id`
    kExcluded,    // notice: `rp_id` already has a passkey for this user
    kLocked,      // notice: too many wrong PINs; `minutes` to wait
    kFailed,      // notice: the KeyStore could not be used
    kDenied,      // notice: access to the keyring was disallowed
    kCurrentPin,  // the current PIN, to change it (Passkeys window)
    kNewPin,      // a new PIN, entered twice, replacing the current one
    kPinChanged,  // notice: the PIN was changed
    kUnreadable,  // notice: the passkey could not be unlocked with this PIN
  };

  HaikuPasskeyPrompt();
  HaikuPasskeyPrompt(const HaikuPasskeyPrompt&);
  ~HaikuPasskeyPrompt();

  Kind kind = Kind::kFailed;
  std::string rp_id;
  std::string user_name;
  std::vector<std::string> accounts;
  bool wrong_pin = false;
  int tries_left = 0;
  int minutes = 0;
  int min_pin_length = 4;
};

// `accepted` is false for Cancel, the close box and Escape. `account` indexes
// `accounts` for kGet, else -1. Runs on the thread that showed the prompt.
using HaikuPasskeyPromptCallback =
    base::OnceCallback<void(bool accepted, std::string pin, int account)>;

// Shows the dialog and returns its id. `callback` runs once, unless the
// dialog is closed with HaikuPasskeyPromptClose() first.
int HaikuPasskeyPromptShow(const HaikuPasskeyPrompt& prompt,
                           HaikuPasskeyPromptCallback callback);
// Closes the dialog without running its callback. An id that is gone is
// ignored.
void HaikuPasskeyPromptClose(int id);

// ---- Menu -> Passkeys...

// The menu item's label, in the user's language.
const char* HaikuPasskeysMenuLabel();
// Opens the Passkeys window (or brings it to the front). Any thread.
void HaikuShowPasskeysWindow();
// What the window's "Change PIN..." button runs, posted to the thread that
// set it. The window shows the button only once this is set.
void HaikuPasskeysSetChangePinCallback(base::RepeatingClosure callback);

}  // namespace ui

#endif  // HAIKU_PORT_OZONE_HAIKU_PASSKEYS_BRIDGE_H_
