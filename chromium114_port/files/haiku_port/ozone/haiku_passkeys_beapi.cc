// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

// The Haiku half of R Chromium's passkeys (haiku_passkeys_bridge.h): the keys
// in the Haiku KeyStore, the dialogs that ask for the R Chromium PIN, and the
// Passkeys window (Menu -> Passkeys...). Chromium
// (content/shell/browser/haiku_passkeys.cc) does the cryptography and decides
// what to ask. In the RTTI target (beapi_views) because of the BWindow
// subclasses; see BUILD.gn.

#include "haiku_passkeys_bridge.h"

#include <stdlib.h>
#include <string.h>

#include <Alert.h>
#include <Application.h>
#include <Autolock.h>
#include <Button.h>
#include <File.h>
#include <FindDirectory.h>
#include <Font.h>
#include <GroupLayout.h>
#include <InterfaceDefs.h>
#include <Key.h>
#include <KeyStore.h>
#include <LayoutBuilder.h>
#include <ListItem.h>
#include <ListView.h>
#include <Locker.h>
#include <Message.h>
#include <Messenger.h>
#include <Path.h>
#include <ScrollView.h>
#include <SpaceLayoutItem.h>
#include <StringView.h>
#include <TextControl.h>
#include <TextView.h>
#include <Window.h>

#include <math.h>

#include <algorithm>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "base/functional/bind.h"
#include "base/location.h"
#include "base/no_destructor.h"
#include "base/synchronization/lock.h"
#include "base/task/single_thread_task_runner.h"

namespace ui {

const char kHaikuPasskeyKeyring[] = "R Chromium passkeys";

HaikuPasskeyPrompt::HaikuPasskeyPrompt() = default;
HaikuPasskeyPrompt::HaikuPasskeyPrompt(const HaikuPasskeyPrompt&) = default;
HaikuPasskeyPrompt::~HaikuPasskeyPrompt() = default;

namespace {

// Korean when it is the user's first language in the Locale preferences,
// English otherwise. Read from the preflet's settings file, as BLocaleRoster
// does, so this does not need liblocale.
bool PreferKorean() {
  static int cached = -1;
  if (cached < 0) {
    int korean = 0;
    BPath path;
    BFile file;
    BMessage settings;
    const char* language = nullptr;
    if (find_directory(B_USER_SETTINGS_DIRECTORY, &path) == B_OK &&
        path.Append("Locale settings") == B_OK &&
        file.SetTo(path.Path(), B_READ_ONLY) == B_OK &&
        settings.Unflatten(&file) == B_OK &&
        settings.FindString("language", 0, &language) == B_OK &&
        language != nullptr && strncmp(language, "ko", 2) == 0) {
      korean = 1;
    }
    cached = korean;
  }
  return cached == 1;
}

const char* Tr(const char* english, const char* korean) {
  return PreferKorean() ? korean : english;
}

// Replaces "%1" and "%2" in `pattern`.
std::string Fill(const char* pattern,
                 const std::string& one,
                 const std::string& two = std::string()) {
  std::string out;
  for (const char* p = pattern; *p != '\0'; ++p) {
    if (p[0] == '%' && (p[1] == '1' || p[1] == '2')) {
      out += p[1] == '1' ? one : two;
      ++p;
      continue;
    }
    out += *p;
  }
  return out;
}

// Haiku scales its UI by the default font size, 12 pt being 1x.
float Scale() {
  const float scale =
      be_plain_font != nullptr ? be_plain_font->Size() / 12.0f : 1.0f;
  return scale < 1.0f ? 1.0f : scale;
}

// ---- KeyStore

status_t EnsureKeyring(BKeyStore& store, const char* keyring) {
  const status_t result = store.AddKeyring(keyring);
  return result == B_NAME_IN_USE ? B_OK : result;
}

HaikuKeyStoreResult ToResult(status_t status) {
  if (status == B_OK)
    return HaikuKeyStoreResult::kOk;
  if (status == B_NOT_ALLOWED)
    return HaikuKeyStoreResult::kDenied;
  return HaikuKeyStoreResult::kFailed;
}

// Finds the key called `identifier` by enumerating the keyring. GetKey would
// do it in one call, but it is a separate permission in keystore_server and
// would mean one more "Application keyring access" question for the user.
status_t FindKeyByIdentifier(BKeyStore& store,
                             const char* keyring,
                             const char* identifier,
                             BKey* found) {
  uint32 cookie = 0;
  while (true) {
    BKey key;
    const status_t result = store.GetNextKey(keyring, B_KEY_TYPE_ANY,
                                             B_KEY_PURPOSE_ANY, cookie, key);
    if (result != B_OK)
      return result;
    if (strcmp(key.Identifier(), identifier) == 0) {
      *found = key;
      return B_OK;
    }
  }
}

// ---- The passkey dialog

const uint32 kMsgPasskeyOk = 'rpkO';
const uint32 kMsgPasskeyCancel = 'rpkC';
const uint32 kMsgPasskeyCloseSilently = 'rpkQ';

struct PendingPrompt {
  scoped_refptr<base::SingleThreadTaskRunner> task_runner;
  HaikuPasskeyPromptCallback callback;
  BMessenger window;
};

struct PromptTable {
  base::Lock lock;
  int next_id = 1;
  std::map<int, PendingPrompt> pending;
};

PromptTable& Prompts() {
  static base::NoDestructor<PromptTable> table;
  return *table;
}

// On the dialog's thread: hands the answer to the thread that asked, unless
// the prompt was closed from that side first.
void AnswerPrompt(int id, bool accepted, const std::string& pin, int account) {
  PendingPrompt prompt;
  {
    PromptTable& table = Prompts();
    base::AutoLock guard(table.lock);
    auto it = table.pending.find(id);
    if (it == table.pending.end())
      return;
    prompt = std::move(it->second);
    table.pending.erase(it);
  }
  prompt.task_runner->PostTask(
      FROM_HERE,
      base::BindOnce(std::move(prompt.callback), accepted, pin, account));
}

// Splits `text` into lines no wider than `width` in `font`: at spaces, and
// inside a word only if the word alone is too wide (whole UTF-8 characters).
// "\n" starts a new line.
std::vector<std::string> WrapText(const BFont& font,
                                  const std::string& text,
                                  float width) {
  std::vector<std::string> lines;
  size_t start = 0;
  while (start <= text.size()) {
    size_t end = text.find('\n', start);
    if (end == std::string::npos)
      end = text.size();
    const std::string paragraph = text.substr(start, end - start);
    std::string line;
    size_t i = 0;
    while (i < paragraph.size()) {
      size_t space = paragraph.find(' ', i);
      if (space == std::string::npos)
        space = paragraph.size();
      std::string word = paragraph.substr(i, space - i);
      i = space + 1;
      std::string candidate = line.empty() ? word : line + " " + word;
      if (font.StringWidth(candidate.c_str()) <= width) {
        line = candidate;
        continue;
      }
      if (!line.empty()) {
        lines.push_back(line);
        line.clear();
      }
      // A word wider than the line on its own: break it by characters.
      while (font.StringWidth(word.c_str()) > width) {
        size_t cut = 0;
        size_t next = 0;
        while (next < word.size()) {
          size_t n = next + 1;
          while (n < word.size() && (word[n] & 0xc0) == 0x80)
            ++n;
          if (font.StringWidth(word.substr(0, n).c_str()) > width)
            break;
          cut = next = n;
        }
        if (cut == 0) {
          cut = 1;
          while (cut < word.size() && (word[cut] & 0xc0) == 0x80)
            ++cut;
        }
        lines.push_back(word.substr(0, cut));
        word = word.substr(cut);
      }
      line = word;
    }
    lines.push_back(line);
    if (end == text.size())
      break;
    start = end + 1;
  }
  return lines;
}

using Kind = HaikuPasskeyPrompt::Kind;

class PasskeyWindow : public BWindow {
 public:
  PasskeyWindow(int id, const HaikuPasskeyPrompt& prompt)
      : BWindow(BRect(0, 0, 100, 100),
                Tr("R Chromium passkey", "R Chromium 패스키"),
                B_TITLED_WINDOW_LOOK,
                B_MODAL_APP_WINDOW_FEEL,
                B_NOT_RESIZABLE | B_NOT_ZOOMABLE | B_NOT_MINIMIZABLE |
                    B_ASYNCHRONOUS_CONTROLS | B_AUTO_UPDATE_SIZE_LIMITS |
                    B_CLOSE_ON_ESCAPE),
        id_(id),
        kind_(prompt.kind),
        min_pin_length_(prompt.min_pin_length > 0 ? prompt.min_pin_length
                                                  : 4) {
    const std::string& rp = prompt.rp_id;
    const std::string& user = prompt.user_name;
    std::string heading;
    std::string text;
    bool notice = false;
    switch (kind_) {
      case Kind::kSetPin:
        heading = Tr("Set a passkey PIN", "패스키 PIN 설정");
        text = Fill(Tr("R Chromium keeps passkeys on this computer and asks "
                       "for a PIN each time one is made or used. Choose a "
                       "PIN of at least %1 characters (letters or digits) "
                       "and enter it twice.",
                       "R Chromium은 패스키를 이 컴퓨터에 저장하고, 패스키를 "
                       "만들거나 쓸 때마다 PIN을 묻습니다. %1자 이상(숫자나 "
                       "문자)의 PIN을 정해 두 번 입력하세요."),
                    std::to_string(min_pin_length_));
        break;
      case Kind::kNewPin:
        heading = Tr("Change the passkey PIN", "패스키 PIN 바꾸기");
        text = Fill(Tr("Choose a new PIN of at least %1 characters and enter "
                       "it twice. Every passkey is locked again with the new "
                       "PIN.",
                       "%1자 이상의 새 PIN을 정해 두 번 입력하세요. 모든 "
                       "패스키가 새 PIN으로 다시 잠깁니다."),
                    std::to_string(min_pin_length_));
        break;
      case Kind::kCurrentPin:
        heading = Tr("Change the passkey PIN", "패스키 PIN 바꾸기");
        text = Tr("Enter your current R Chromium PIN.",
                  "지금 쓰는 R Chromium PIN을 입력하세요.");
        break;
      case Kind::kCreate:
        heading = Tr("Create a passkey", "패스키 만들기");
        text = Fill(Tr("Save a passkey for %1 on %2 in R Chromium?\n"
                       "Enter your R Chromium PIN to continue.",
                       "%2의 %1 계정 패스키를 R Chromium에 저장할까요?\n"
                       "계속하려면 R Chromium PIN을 입력하세요."),
                    user.empty() ? Tr("this account", "이") : user, rp);
        break;
      case Kind::kGet:
        heading = Tr("Sign in with a passkey", "패스키로 로그인");
        text = Fill(prompt.accounts.size() > 1
                        ? Tr("Choose an account to sign in to %1 with, and "
                             "enter your R Chromium PIN.",
                             "%1에 로그인할 계정을 고르고 R Chromium PIN을 "
                             "입력하세요.")
                        : Tr("Sign in to %1 as %2?\n"
                             "Enter your R Chromium PIN to continue.",
                             "%1에 %2(으)로 로그인할까요?\n"
                             "계속하려면 R Chromium PIN을 입력하세요."),
                    rp,
                    prompt.accounts.empty() ? std::string()
                                            : prompt.accounts[0]);
        break;
      case Kind::kNoPasskey:
        notice = true;
        heading = Tr("No passkey", "패스키 없음");
        text = Fill(Tr("R Chromium has no passkey for %1 on this computer. "
                       "Sign in another way.",
                       "이 컴퓨터의 R Chromium에는 %1의 패스키가 없습니다. "
                       "다른 방법으로 로그인하세요."),
                    rp);
        break;
      case Kind::kExcluded:
        notice = true;
        heading = Tr("Passkey already saved", "이미 저장된 패스키");
        text = Fill(Tr("R Chromium already has a passkey for this account on "
                       "%1.",
                       "R Chromium에 이미 %1의 이 계정 패스키가 있습니다."),
                    rp);
        break;
      case Kind::kLocked:
        notice = true;
        heading = Tr("PIN locked", "PIN 잠김");
        text = Fill(Tr("The PIN was entered wrongly too many times. Try "
                       "again in %1 minutes.",
                       "PIN을 너무 여러 번 틀렸습니다. %1분 뒤에 다시 "
                       "시도하세요."),
                    std::to_string(prompt.minutes > 0 ? prompt.minutes : 1));
        break;
      case Kind::kDenied:
        notice = true;
        heading = Tr("Keyring access denied", "키링 접근 거부됨");
        text = Fill(Tr("R Chromium keeps passkeys in the \"%1\" keyring, and "
                       "access to it was disallowed. Allow it when the "
                       "system asks, to use passkeys.",
                       "R Chromium은 패스키를 \"%1\" 키링에 저장하는데, "
                       "접근이 거부되었습니다. 패스키를 쓰려면 시스템이 물을 "
                       "때 허용하세요."),
                    kHaikuPasskeyKeyring);
        break;
      case Kind::kPinChanged:
        notice = true;
        heading = Tr("PIN changed", "PIN을 바꿨습니다");
        text = Tr("The R Chromium PIN was changed, and every passkey is now "
                  "locked with the new PIN.",
                  "R Chromium PIN을 바꿨고, 모든 패스키가 새 PIN으로 "
                  "잠겼습니다.");
        break;
      case Kind::kUnreadable:
        notice = true;
        heading = Tr("Passkey unreadable", "패스키를 열 수 없음");
        text = Fill(Tr("This passkey for %1 could not be unlocked with the "
                       "current PIN. It may have been saved under an earlier "
                       "PIN that was forgotten.",
                       "%1의 이 패스키를 지금 PIN으로 열지 못했습니다. 예전에 "
                       "지운 PIN으로 저장된 패스키일 수 있습니다."),
                    rp);
        break;
      case Kind::kFailed:
        notice = true;
        heading = Tr("Passkeys unavailable", "패스키를 쓸 수 없음");
        text = Tr("R Chromium could not reach the Haiku KeyStore, where it "
                  "keeps passkeys.",
                  "R Chromium이 패스키를 저장하는 Haiku 키스토어에 접근하지 "
                  "못했습니다.");
        break;
    }

    const float width = roundf(380.0f * Scale());

    BStringView* heading_view = new BStringView("heading", heading.c_str());
    BFont bold(be_bold_font);
    bold.SetSize(be_bold_font->Size() * 1.15f);
    heading_view->SetFont(&bold);

    // The message as lines of BStringViews, wrapped here: a word-wrapped
    // BTextView gets no height in a layout until it has a width.
    BGroupLayout* layout = BLayoutBuilder::Group<>(this, B_VERTICAL)
                               .SetInsets(B_USE_WINDOW_SPACING)
                               .Add(heading_view)
                               .Layout();
    BGroupLayout* message = new BGroupLayout(B_VERTICAL, 0);
    layout->AddItem(message);
    for (const std::string& line : WrapText(*be_plain_font, text, width))
      message->AddView(new BStringView(nullptr, line.c_str()));
    layout->AddItem(
        BSpaceLayoutItem::CreateVerticalStrut(be_plain_font->Size() * 0.3f));

    if (kind_ == Kind::kGet && prompt.accounts.size() > 1) {
      accounts_ = new BListView("accounts", B_SINGLE_SELECTION_LIST);
      for (const std::string& account : prompt.accounts)
        accounts_->AddItem(new BStringItem(account.c_str()));
      accounts_->Select(0);
      BScrollView* scroller =
          new BScrollView("accounts scroller", accounts_, 0, false, true);
      const float row = be_plain_font->Size() * 1.6f;
      const int rows =
          prompt.accounts.size() < 5 ? static_cast<int>(prompt.accounts.size())
                                     : 5;
      scroller->SetExplicitMinSize(BSize(width, row * rows + 6));
      scroller->SetExplicitMaxSize(BSize(width, row * rows + 6));
      layout->AddView(scroller);
    }

    const bool two_pins = kind_ == Kind::kSetPin || kind_ == Kind::kNewPin;
    if (!notice) {
      pin_ = new BTextControl(
          "pin", two_pins ? Tr("New PIN:", "새 PIN:") : Tr("PIN:", "PIN:"), "",
          nullptr);
      pin_->TextView()->HideTyping(true);
      pin_->TextView()->SetMaxBytes(63);
      BLayoutBuilder::Grid<> grid(B_USE_DEFAULT_SPACING, B_USE_SMALL_SPACING);
      grid.AddTextControl(pin_, 0, 0);
      if (two_pins) {
        confirm_ = new BTextControl("confirm", Tr("Confirm PIN:", "PIN 확인:"),
                                    "", nullptr);
        confirm_->TextView()->HideTyping(true);
        confirm_->TextView()->SetMaxBytes(63);
        grid.AddTextControl(confirm_, 0, 1);
      }
      layout->AddItem(grid.Layout());
    }

    error_ = new BStringView("error", "");
    error_->SetHighColor(ui_color(B_FAILURE_COLOR));
    layout->AddView(error_);
    if (prompt.wrong_pin) {
      ShowError(prompt.tries_left > 0
                    ? Fill(Tr("Wrong PIN. %1 tries left before it locks.",
                              "PIN이 틀렸습니다. %1번 더 틀리면 잠깁니다."),
                           std::to_string(prompt.tries_left))
                    : std::string(Tr("Wrong PIN.", "PIN이 틀렸습니다.")));
    } else {
      error_->Hide();
    }

    BButton* ok = new BButton(
        "ok",
        notice     ? Tr("OK", "확인")
        : two_pins ? Tr("Set PIN", "PIN 설정")
                   : Tr("Continue", "계속"),
        new BMessage(kMsgPasskeyOk));
    BGroupLayout* buttons =
        BLayoutBuilder::Group<>(B_HORIZONTAL).AddGlue().Layout();
    if (!notice) {
      buttons->AddView(new BButton("cancel", Tr("Cancel", "취소"),
                                   new BMessage(kMsgPasskeyCancel)));
    }
    buttons->AddView(ok);
    layout->AddItem(buttons);
    SetDefaultButton(ok);

    ResizeToPreferred();
    if (pin_ != nullptr)
      pin_->MakeFocus(true);
    CenterOnScreen();
  }

  void MessageReceived(BMessage* message) override {
    switch (message->what) {
      case kMsgPasskeyOk:
        Accept();
        return;
      case kMsgPasskeyCancel:
        Finish(false, std::string(), -1);
        return;
      case kMsgPasskeyCloseSilently:
        done_ = true;
        Quit();
        return;
    }
    BWindow::MessageReceived(message);
  }

  // The close box and Escape.
  bool QuitRequested() override {
    if (!done_) {
      done_ = true;
      AnswerPrompt(id_, false, std::string(), -1);
    }
    return true;
  }

 private:
  void ShowError(const std::string& text) {
    error_->SetText(text.c_str());
    if (error_->IsHidden())
      error_->Show();
  }

  void Accept() {
    if (pin_ == nullptr) {
      Finish(true, std::string(), -1);
      return;
    }
    std::string pin = pin_->Text();
    if (static_cast<int>(pin.size()) < min_pin_length_) {
      ShowError(Fill(
          Tr("The PIN has at least %1 characters.", "PIN은 %1자 이상입니다."),
          std::to_string(min_pin_length_)));
      pin_->MakeFocus(true);
      return;
    }
    if (confirm_ != nullptr && pin != confirm_->Text()) {
      ShowError(
          Tr("The two PINs are not the same.", "두 PIN이 서로 다릅니다."));
      confirm_->SetText("");
      confirm_->MakeFocus(true);
      return;
    }
    int account = -1;
    if (kind_ == Kind::kGet) {
      account = accounts_ != nullptr ? accounts_->CurrentSelection() : 0;
      if (account < 0)
        account = 0;
    }
    Finish(true, pin, account);
    std::fill(pin.begin(), pin.end(), '\0');
  }

  void Finish(bool accepted, const std::string& pin, int account) {
    if (done_)
      return;
    done_ = true;
    AnswerPrompt(id_, accepted, pin, account);
    if (pin_ != nullptr)
      pin_->SetText("");
    if (confirm_ != nullptr)
      confirm_->SetText("");
    Quit();
  }

  const int id_;
  const Kind kind_;
  const int min_pin_length_;
  bool done_ = false;
  BTextControl* pin_ = nullptr;
  BTextControl* confirm_ = nullptr;
  BListView* accounts_ = nullptr;
  BStringView* error_ = nullptr;
};

// ---- The Passkeys window (Menu -> Passkeys...)

const uint32 kMsgPasskeysSelect = 'rpkS';
const uint32 kMsgPasskeysDelete = 'rpkD';
const uint32 kMsgPasskeysReset = 'rpkR';
const uint32 kMsgPasskeysChangePin = 'rpkP';

struct ChangePinTarget {
  base::Lock lock;
  scoped_refptr<base::SingleThreadTaskRunner> task_runner;
  base::RepeatingClosure callback;
};

ChangePinTarget& GetChangePinTarget() {
  static base::NoDestructor<ChangePinTarget> target;
  return *target;
}

bool HasChangePin() {
  ChangePinTarget& target = GetChangePinTarget();
  base::AutoLock guard(target.lock);
  return target.task_runner && target.callback;
}

void RunChangePin() {
  ChangePinTarget& target = GetChangePinTarget();
  base::AutoLock guard(target.lock);
  if (target.task_runner && target.callback)
    target.task_runner->PostTask(FROM_HERE, target.callback);
}

// One "key=hex" line of a record that content/shell/browser/
// haiku_passkeys.cc wrote. The names and the site are not encrypted; the
// private key is.
std::string RecordField(const std::string& record, const char* name) {
  const std::string key = std::string(name) + "=";
  size_t at = 0;
  while (at < record.size()) {
    size_t end = record.find('\n', at);
    if (end == std::string::npos)
      end = record.size();
    if (record.compare(at, key.size(), key) == 0) {
      std::string out;
      for (size_t i = at + key.size(); i + 1 < end; i += 2) {
        char hex[3] = {record[i], record[i + 1], 0};
        out += static_cast<char>(strtol(hex, nullptr, 16));
      }
      return out;
    }
    at = end + 1;
  }
  return std::string();
}

class PasskeyListItem : public BStringItem {
 public:
  PasskeyListItem(const char* label, const std::string& identifier)
      : BStringItem(label), identifier_(identifier) {}
  const std::string& identifier() const { return identifier_; }

 private:
  std::string identifier_;
};

class PasskeysWindow;
BLocker g_passkeys_window_lock("rchromium passkeys window");
PasskeysWindow* g_passkeys_window = nullptr;

class PasskeysWindow : public BWindow {
 public:
  PasskeysWindow()
      : BWindow(BRect(0, 0, 100, 100),
                Tr("Passkeys", "패스키"),
                B_TITLED_WINDOW,
                B_ASYNCHRONOUS_CONTROLS | B_AUTO_UPDATE_SIZE_LIMITS) {
    const float scale = Scale();
    list_ = new BListView("passkeys", B_SINGLE_SELECTION_LIST);
    list_->SetSelectionMessage(new BMessage(kMsgPasskeysSelect));
    BScrollView* scroller =
        new BScrollView("passkeys scroller", list_, 0, false, true);
    scroller->SetExplicitMinSize(
        BSize(roundf(420 * scale), roundf(180 * scale)));
    status_ = new BStringView("status", "");
    delete_ = new BButton(
        "delete", Tr("Delete" B_UTF8_ELLIPSIS, "삭제" B_UTF8_ELLIPSIS),
        new BMessage(kMsgPasskeysDelete));
    change_pin_ = new BButton(
        "change pin",
        Tr("Change PIN" B_UTF8_ELLIPSIS, "PIN 바꾸기" B_UTF8_ELLIPSIS),
        new BMessage(kMsgPasskeysChangePin));
    BButton* reset = new BButton(
        "reset",
        Tr("Forget PIN and all passkeys" B_UTF8_ELLIPSIS,
           "PIN과 모든 패스키 지우기" B_UTF8_ELLIPSIS),
        new BMessage(kMsgPasskeysReset));
    BLayoutBuilder::Group<>(this, B_VERTICAL)
        .SetInsets(B_USE_WINDOW_SPACING)
        .Add(new BStringView(
            "about", Tr("Passkeys R Chromium keeps on this computer:",
                        "이 컴퓨터의 R Chromium에 저장된 패스키:")))
        .Add(scroller)
        .Add(status_)
        .AddGroup(B_HORIZONTAL)
        .Add(reset)
        .Add(change_pin_)
        .AddGlue()
        .Add(delete_)
        .End();
    CenterOnScreen();
    Reload();
  }

  bool QuitRequested() override {
    BAutolock guard(g_passkeys_window_lock);
    g_passkeys_window = nullptr;
    return true;
  }

  void Reload() {
    while (list_->CountItems() > 0)
      delete list_->RemoveItem(list_->CountItems() - 1);
    bool has_pin = false;
    BKeyStore store;
    status_t result = EnsureKeyring(store, kHaikuPasskeyKeyring);
    uint32 cookie = 0;
    while (result == B_OK) {
      BKey key;
      result = store.GetNextKey(kHaikuPasskeyKeyring, B_KEY_TYPE_ANY,
                                B_KEY_PURPOSE_ANY, cookie, key);
      if (result != B_OK)
        break;
      if (strcmp(key.Identifier(), "pin") == 0) {
        has_pin = true;
        continue;
      }
      if (strncmp(key.Identifier(), "passkey-", 8) != 0)
        continue;
      const std::string record(reinterpret_cast<const char*>(key.Data()),
                               key.DataLength());
      std::string name = RecordField(record, "name");
      const std::string display = RecordField(record, "display");
      if (name.empty())
        name = display;
      std::string label = RecordField(record, "rp");
      if (!name.empty())
        label += "  \xe2\x80\x94  " + name;
      list_->AddItem(new PasskeyListItem(label.c_str(), key.Identifier()));
    }
    if (result == B_NOT_ALLOWED) {
      status_->SetText(Tr("Access to the keyring was disallowed.",
                          "키링 접근이 거부되었습니다."));
    } else if (result != B_OK && result != B_ENTRY_NOT_FOUND) {
      status_->SetText(Tr("The Haiku KeyStore could not be read.",
                          "Haiku 키스토어를 읽지 못했습니다."));
    } else if (list_->CountItems() == 0) {
      status_->SetText(Tr("No passkeys saved.", "저장된 패스키가 없습니다."));
    } else {
      status_->SetText("");
    }
    delete_->SetEnabled(false);
    change_pin_->SetEnabled(has_pin && HasChangePin());
  }

  void MessageReceived(BMessage* message) override {
    switch (message->what) {
      case kMsgPasskeysSelect:
        delete_->SetEnabled(list_->CurrentSelection() >= 0);
        return;
      case kMsgPasskeysChangePin:
        RunChangePin();
        return;
      case kMsgPasskeysDelete: {
        PasskeyListItem* item = static_cast<PasskeyListItem*>(
            list_->ItemAt(list_->CurrentSelection()));
        if (item == nullptr)
          return;
        const std::string question = Fill(
            Tr("Delete the passkey \"%1\"? You will not be able to sign in "
               "with it again.",
               "\"%1\" 패스키를 삭제할까요? 이 패스키로는 다시 로그인할 수 "
               "없습니다."),
            item->Text());
        BAlert* alert = new BAlert("delete passkey", question.c_str(),
                                   Tr("Cancel", "취소"), Tr("Delete", "삭제"),
                                   nullptr, B_WIDTH_AS_USUAL, B_WARNING_ALERT);
        alert->SetShortcut(0, B_ESCAPE);
        if (alert->Go() == 1) {
          BKeyStore store;
          BKey key;
          if (FindKeyByIdentifier(store, kHaikuPasskeyKeyring,
                                  item->identifier().c_str(), &key) == B_OK) {
            store.RemoveKey(kHaikuPasskeyKeyring, key);
          }
          Reload();
        }
        return;
      }
      case kMsgPasskeysReset: {
        BAlert* alert = new BAlert(
            "reset passkeys",
            Tr("Forget the R Chromium PIN and delete every passkey R "
               "Chromium keeps? The next passkey you create asks for a new "
               "PIN.",
               "R Chromium PIN을 지우고 저장된 패스키를 모두 삭제할까요? "
               "다음에 패스키를 만들 때 새 PIN을 정합니다."),
            Tr("Cancel", "취소"), Tr("Delete all", "모두 삭제"), nullptr,
            B_WIDTH_AS_USUAL, B_STOP_ALERT);
        alert->SetShortcut(0, B_ESCAPE);
        if (alert->Go() == 1) {
          BKeyStore store;
          // Deleting shifts the enumeration, so start over after each.
          for (int guard = 0; guard < 10000; ++guard) {
            uint32 cookie = 0;
            BKey key;
            if (store.GetNextKey(kHaikuPasskeyKeyring, B_KEY_TYPE_ANY,
                                 B_KEY_PURPOSE_ANY, cookie, key) != B_OK ||
                store.RemoveKey(kHaikuPasskeyKeyring, key) != B_OK) {
              break;
            }
          }
          Reload();
        }
        return;
      }
    }
    BWindow::MessageReceived(message);
  }

 private:
  BListView* list_ = nullptr;
  BStringView* status_ = nullptr;
  BButton* delete_ = nullptr;
  BButton* change_pin_ = nullptr;
};

}  // namespace

HaikuKeyStoreResult HaikuKeyStoreReadAll(
    const std::string& keyring,
    std::vector<HaikuKeyStoreEntry>* entries) {
  entries->clear();
  BKeyStore store;
  status_t result = EnsureKeyring(store, keyring.c_str());
  if (result != B_OK)
    return ToResult(result);
  uint32 cookie = 0;
  while (true) {
    BKey key;
    result = store.GetNextKey(keyring.c_str(), B_KEY_TYPE_ANY,
                              B_KEY_PURPOSE_ANY, cookie, key);
    if (result == B_ENTRY_NOT_FOUND)
      break;
    if (result != B_OK)
      return ToResult(result);
    HaikuKeyStoreEntry entry;
    entry.identifier = key.Identifier();
    const uint8* data = key.Data();
    entry.data.assign(data, data + key.DataLength());
    entries->push_back(std::move(entry));
  }
  return HaikuKeyStoreResult::kOk;
}

HaikuKeyStoreResult HaikuKeyStoreAdd(const std::string& keyring,
                                     HaikuKeyPurpose purpose,
                                     const std::string& identifier,
                                     const std::string& secondary_identifier,
                                     const std::vector<uint8_t>& data) {
  BKeyStore store;
  status_t result = EnsureKeyring(store, keyring.c_str());
  if (result != B_OK)
    return ToResult(result);
  BKey old;
  result = FindKeyByIdentifier(store, keyring.c_str(), identifier.c_str(),
                               &old);
  if (result == B_OK) {
    result = store.RemoveKey(keyring.c_str(), old);
    if (result != B_OK)
      return ToResult(result);
  } else if (result != B_ENTRY_NOT_FOUND) {
    return ToResult(result);
  }
  BKey key(purpose == HaikuKeyPurpose::kWeb ? B_KEY_PURPOSE_WEB
                                            : B_KEY_PURPOSE_GENERIC,
           identifier.c_str(), secondary_identifier.c_str(),
           reinterpret_cast<const uint8*>(data.data()), data.size());
  return ToResult(store.AddKey(keyring.c_str(), key));
}

HaikuKeyStoreResult HaikuKeyStoreRemove(const std::string& keyring,
                                        const std::string& identifier) {
  BKeyStore store;
  status_t result = EnsureKeyring(store, keyring.c_str());
  if (result != B_OK)
    return ToResult(result);
  BKey key;
  result = FindKeyByIdentifier(store, keyring.c_str(), identifier.c_str(),
                               &key);
  if (result == B_ENTRY_NOT_FOUND)
    return HaikuKeyStoreResult::kOk;
  if (result != B_OK)
    return ToResult(result);
  return ToResult(store.RemoveKey(keyring.c_str(), key));
}

int HaikuPasskeyPromptShow(const HaikuPasskeyPrompt& prompt,
                           HaikuPasskeyPromptCallback callback) {
  int id;
  {
    PromptTable& table = Prompts();
    base::AutoLock guard(table.lock);
    id = table.next_id++;
    PendingPrompt pending;
    pending.task_runner = base::SingleThreadTaskRunner::GetCurrentDefault();
    pending.callback = std::move(callback);
    table.pending[id] = std::move(pending);
  }
  if (be_app == nullptr) {
    AnswerPrompt(id, false, std::string(), -1);
    return id;
  }
  PasskeyWindow* window = new PasskeyWindow(id, prompt);
  {
    PromptTable& table = Prompts();
    base::AutoLock guard(table.lock);
    auto it = table.pending.find(id);
    if (it != table.pending.end())
      it->second.window = BMessenger(window);
  }
  window->Show();
  return id;
}

void HaikuPasskeyPromptClose(int id) {
  BMessenger window;
  {
    PromptTable& table = Prompts();
    base::AutoLock guard(table.lock);
    auto it = table.pending.find(id);
    if (it == table.pending.end())
      return;
    window = it->second.window;
    table.pending.erase(it);
  }
  if (window.IsValid())
    window.SendMessage(kMsgPasskeyCloseSilently);
}

const char* HaikuPasskeysMenuLabel() {
  return Tr("Passkeys" B_UTF8_ELLIPSIS, "패스키" B_UTF8_ELLIPSIS);
}

void HaikuShowPasskeysWindow() {
  BAutolock guard(g_passkeys_window_lock);
  if (g_passkeys_window == nullptr) {
    g_passkeys_window = new PasskeysWindow();
    g_passkeys_window->Show();
    return;
  }
  if (g_passkeys_window->Lock()) {
    g_passkeys_window->Reload();
    g_passkeys_window->Activate(true);
    g_passkeys_window->Unlock();
  }
}

void HaikuPasskeysSetChangePinCallback(base::RepeatingClosure callback) {
  ChangePinTarget& target = GetChangePinTarget();
  base::AutoLock guard(target.lock);
  target.task_runner = base::SingleThreadTaskRunner::GetCurrentDefault();
  target.callback = std::move(callback);
}

}  // namespace ui
