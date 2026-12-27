// Every class in this file derives from a BeAPI class, and that is the whole
// reason the file exists separately from haiku_window.cc.
//
// Haiku builds libbe.so with RTTI and uses it: BWindow::_FindView() does a
// dynamic_cast<BView*> on the handler for every message the window looper
// delivers, to decide which view a message belongs to. Chromium builds with
// -fno-rtti (build/config/compiler/BUILD.gn leaves use_rtti false), so a BView
// subclass compiled as part of an ordinary Chromium target has no typeinfo for
// that cast to walk -- __dynamic_cast reads a null typeinfo pointer and faults
// at offset 4. That was content_shell dying about a second after its window
// appeared, on the thread named "w>R Chromium", the window's own looper.
//
// Compiling the whole ozone target with RTTI does not work either: the other
// classes there derive from Chromium bases (CursorFactory, PlatformScreen,
// SurfaceFactoryOzone), whose typeinfo does not exist to point at, and the link
// fails with "undefined reference to typeinfo for ui::CursorFactory". So the
// BeAPI-derived classes live here, in their own source_set built with RTTI,
// and everything else stays as it was.

#include "haiku_window.h"

#include <stdlib.h>

#include <Alert.h>
#include <AppDefs.h>
#include <Application.h>
#include <Button.h>
#include <Entry.h>
#include <Font.h>
#include <ListView.h>
#include <MessageFilter.h>
#include <Mime.h>
#include <Roster.h>
#include <String.h>
#include <Bitmap.h>
#include <Clipboard.h>
#include <ControlLook.h>
#include <Cursor.h>
#include <Autolock.h>
#include <Directory.h>
#include <File.h>
#include <FindDirectory.h>
#include <InterfaceDefs.h>
#include <ListItem.h>
#include <Looper.h>
#include <MenuItem.h>
#include <Message.h>
#include <Messenger.h>
#include <OutlineListView.h>
#include <Path.h>
#include <PopUpMenu.h>
#include <ScrollView.h>
#include <TextControl.h>
#include <TextView.h>
#include <Node.h>
#include <NodeInfo.h>
#include <Window.h>

#include <math.h>
#include <time.h>
#include <unistd.h>

#include <image.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include "base/functional/bind.h"
#include "base/location.h"
#include "base/no_destructor.h"
#include "base/synchronization/lock.h"
#include "base/strings/utf_string_conversions.h"
#include "base/task/single_thread_task_runner.h"
#include "haiku_beapi_looper.h"
#include "haiku_browser_chrome.h"
#include "haiku_passkeys_bridge.h"
#include "haiku_event_translation.h"
#include "haiku_window_manager.h"
#include "ui/events/base_event_utils.h"
#include "ui/events/event.h"
#include "ui/events/keycodes/dom/dom_code.h"
#include "ui/events/keycodes/dom/dom_key.h"
#include "ui/events/keycodes/keyboard_code_conversion.h"
#include "ui/gfx/geometry/point_conversions.h"
#include "ui/platform_window/platform_window_delegate.h"

// The command line, as libroot keeps it (BApplication reads these too).
extern "C" {
extern int __libc_argc;
extern char** __libc_argv;
}

namespace ui {
namespace {

// The window's name, which is the application's name and not the page's.
// RCH_APP_NAME is how an installed web app says what it is called: R Twitter's
// launcher sets it, and then every window R Twitter opens says R Twitter.
//
// It has to be answered here, in the constructor, rather than left to
// SetTitle(). content_shell with toolkit_views off has no browser chrome and
// never pushes the page title down to the platform window, so whatever name
// the BWindow is born with is the name it keeps.
const char* WindowTitle() {
  const char* name = getenv("RCH_APP_NAME");
  return (name != nullptr && name[0] != '\0') ? name : "R Chromium";
}

constexpr uint32 kMsgSaveImage = 'rchW';

class BrowserNativeWindow : public BWindow {
 public:
  explicit BrowserNativeWindow(BRect frame)
      : BWindow(frame, WindowTitle(), B_TITLED_WINDOW,
                B_ASYNCHRONOUS_CONTROLS) {}

  bool QuitRequested() override {
    fprintf(stderr, "[RCH] BrowserNativeWindow::QuitRequested\n");
    // Never let BWindow quit itself: ozone owns this window and deletes it in
    // ~HaikuWindow once the Shell is gone. Ask the Shell to close instead; the
    // canvas view carries the only route to the UI thread. If it is not wired
    // up yet (a window closed before its first frame), fall back to hiding.
    BView* canvas = FindView("Chromium canvas");
    if (canvas != nullptr &&
        static_cast<HaikuContentView*>(canvas)->RequestClose())
      return false;
    Hide();
    return false;
  }

  // Called with the window locked, on its looper thread.
  void WindowActivated(bool active) override {
    BWindow::WindowActivated(active);
    if (!activation_callback_.is_null())
      activation_callback_.Run(active);
  }

  void MessageReceived(BMessage* message) override {
    if (message->what == kMsgSaveImage) {
      if (!save_image_callback_.is_null())
        save_image_task_runner_->PostTask(FROM_HERE,
                                          std::move(save_image_callback_));
      return;
    }
    BWindow::MessageReceived(message);
  }

  // BWindow eats every key pressed with Command: it runs the shortcut, or
  // drops the key when there is none. In the page that left Command+C, V, X,
  // A and Z doing nothing -- the default B_COPY and friends went to the
  // canvas, which has no text of its own -- so the page gets those keys as
  // they are (EventFlagsFromHaiku reads Command as Control). Command+Q, the
  // window's own shortcuts (W, N, T, L, the arrows) and the system's
  // Control+Command ones stay with the window.
  void DispatchMessage(BMessage* message, BHandler* target) override {
    if (message->what == B_KEY_DOWN && target != nullptr &&
        target == CurrentFocus() && IsPageShortcut(message)) {
      BView* canvas = FindView("Chromium canvas");
      if (canvas != nullptr && target == canvas) {
        canvas->MessageReceived(message);
        return;
      }
    }
    BWindow::DispatchMessage(message, target);
  }

  bool IsPageShortcut(BMessage* message) {
    int32 mods = 0;
    const char* bytes = nullptr;
    if (message->FindInt32("modifiers", &mods) != B_OK ||
        (mods & B_COMMAND_KEY) == 0 || (mods & B_CONTROL_KEY) != 0 ||
        message->FindString("bytes", &bytes) != B_OK || bytes == nullptr ||
        bytes[0] == '\0')
      return false;
    const uint32 key = static_cast<uint8>(bytes[0]);
    if (key == 'q' || key == 'Q' || key == B_ESCAPE || key == B_TAB)
      return false;
    switch (key) {
      case 'x': case 'X': case 'c': case 'C':
      case 'v': case 'V': case 'a': case 'A':
        return true;  // BWindow's own B_CUT, B_COPY, B_PASTE, B_SELECT_ALL
    }
    return !HasShortcut(key, mods);
  }

  // With the window locked. `where` is on the screen; the callback runs on
  // `task_runner`.
  void ShowImageMenu(BPoint where,
                     scoped_refptr<base::SingleThreadTaskRunner> task_runner,
                     base::OnceClosure callback) {
    save_image_task_runner_ = std::move(task_runner);
    save_image_callback_ = std::move(callback);
    BPopUpMenu* menu = new BPopUpMenu("image", false, false);
    menu->AddItem(new BMenuItem("Save image", new BMessage(kMsgSaveImage)));
    menu->SetTargetForItems(this);
    menu->SetAsyncAutoDestruct(true);
    // A click that has not moved off this spot leaves the menu open.
    const BRect click(where.x - 4, where.y - 4, where.x + 4, where.y + 4);
    menu->Go(where + BPoint(1, 1), true, true, click, true);
  }

  // Set with the window locked (SetWindowActivationCallback()).
  void SetActivationCallback(base::RepeatingCallback<void(bool)> callback) {
    activation_callback_ = std::move(callback);
  }

 private:
  base::RepeatingCallback<void(bool)> activation_callback_;
  scoped_refptr<base::SingleThreadTaskRunner> save_image_task_runner_;
  base::OnceClosure save_image_callback_;
};

gfx::Point ToPoint(BPoint where) {
  return gfx::Point(static_cast<int>(where.x), static_cast<int>(where.y));
}

// Haiku delivers the button and modifier state in the message being handled
// rather than as arguments, so the hooks below have to go and read it.
void ReadInputState(BView* view, int32* buttons, int32* modifiers) {
  *buttons = 0;
  *modifiers = 0;
  BWindow* window = view->Window();
  BMessage* message = window != nullptr ? window->CurrentMessage() : nullptr;
  if (message == nullptr)
    return;
  message->FindInt32("buttons", buttons);
  message->FindInt32("modifiers", modifiers);
}

// The event flag of the button in `buttons`.
int ButtonFlag(int32 buttons) {
  if ((buttons & B_PRIMARY_MOUSE_BUTTON) != 0)
    return EF_LEFT_MOUSE_BUTTON;
  if ((buttons & B_SECONDARY_MOUSE_BUTTON) != 0)
    return EF_RIGHT_MOUSE_BUTTON;
  if ((buttons & B_TERTIARY_MOUSE_BUTTON) != 0)
    return EF_MIDDLE_MOUSE_BUTTON;
  return EF_NONE;
}

}  // namespace

// haiku_window.cc cannot name BrowserNativeWindow: it is defined here so
// that its typeinfo is emitted by an RTTI translation unit.
BWindow* CreateBrowserNativeWindow(BRect frame) {
  return new BrowserNativeWindow(frame);
}

HaikuContentView::HaikuContentView()
    : BView("Chromium canvas",
            B_WILL_DRAW | B_FRAME_EVENTS | B_NAVIGABLE |
                // Input method compositions come here, inline, instead of
                // going to input_server's bottom-line window.
                B_INPUT_METHOD_AWARE) {
  SetViewColor(B_TRANSPARENT_COLOR);
}

HaikuContentView::~HaikuContentView() = default;

void HaikuContentView::SetSinks(
    scoped_refptr<base::SingleThreadTaskRunner> ui_task_runner,
    EventSink event_sink,
    BoundsSink bounds_sink,
    CloseSink close_sink) {
  ui_task_runner_ = std::move(ui_task_runner);
  event_sink_ = std::move(event_sink);
  bounds_sink_ = std::move(bounds_sink);
  close_sink_ = std::move(close_sink);
}

bool HaikuContentView::RequestClose() {
  if (!ui_task_runner_ || close_sink_.is_null())
    return false;
  ui_task_runner_->PostTask(FROM_HERE, close_sink_);
  return true;
}

void HaikuContentView::Draw(BRect update_rect) {
  BAutolock lock(&frame_lock_);
  // No logging here: Draw runs once per presented frame.
  if (frame_ != nullptr)
    DrawBitmap(frame_.get(), update_rect, update_rect);
}

void HaikuContentView::AttachedToWindow() {
  BView::AttachedToWindow();

  // The view is constructed with the layout-style BView constructor, so it has
  // no frame of its own until something gives it one. Fill the window and keep
  // following it, otherwise the canvas is zero-sized and nothing is drawn.
  BWindow* window = Window();
  if (window != nullptr) {
    // Sit below whatever chrome occupies the top inset and fill the rest.
    // B_FOLLOW_ALL_SIDES keeps each edge a fixed distance from the matching
    // window edge, so the gap at the top survives every resize without this
    // view having to recompute anything.
    MoveTo(0, top_inset_);
    ResizeTo(window->Bounds().Width(),
             window->Bounds().Height() - top_inset_);
    SetResizingMode(B_FOLLOW_ALL_SIDES);
  }

  // Without focus this view never sees KeyDown.
  MakeFocus(true);
}

void HaikuContentView::Present(const void* pixels,
                               int width,
                               int height,
                               size_t row_bytes,
                               const gfx::Rect& damage) {
  if (pixels == nullptr || width <= 0 || height <= 0)
    return;

  // Clip the damage to the frame, and treat an empty rect as the whole thing.
  gfx::Rect dirty = damage;
  dirty.Intersect(gfx::Rect(0, 0, width, height));
  bool full = dirty.IsEmpty();

  {
    BAutolock lock(&frame_lock_);
    if (frame_ == nullptr || frame_->Bounds().IntegerWidth() + 1 != width ||
        frame_->Bounds().IntegerHeight() + 1 != height) {
      frame_ = std::make_unique<BBitmap>(BRect(0, 0, width - 1, height - 1),
                                         B_RGBA32);
      if (frame_->InitCheck() != B_OK) {
        frame_.reset();
        return;
      }
      // A bitmap that was just created holds nothing, so the damage viz
      // reports is not enough to fill it.
      full = true;
    }

    auto* destination = static_cast<uint8*>(frame_->Bits());
    const size_t destination_stride = frame_->BytesPerRow();
    const auto* source = static_cast<const uint8*>(pixels);
    if (full) {
      const size_t copy_bytes = std::min(destination_stride, row_bytes);
      for (int y = 0; y < height; ++y)
        std::memcpy(destination + y * destination_stride,
                    source + y * row_bytes, copy_bytes);
    } else {
      // Both buffers are 32-bit, so a column offset is four bytes per pixel.
      const size_t offset = static_cast<size_t>(dirty.x()) * 4;
      const size_t copy_bytes = static_cast<size_t>(dirty.width()) * 4;
      for (int y = dirty.y(); y < dirty.bottom(); ++y)
        std::memcpy(destination + y * destination_stride + offset,
                    source + y * row_bytes + offset, copy_bytes);
    }
  }

  BWindow* window = Window();
  if (window != nullptr && window->Lock()) {
    if (full) {
      Invalidate();
    } else {
      // Draw() gets this rect as its update_rect and blits just that much.
      Invalidate(BRect(dirty.x(), dirty.y(), dirty.right() - 1,
                       dirty.bottom() - 1));
    }
    window->Unlock();
  }
}

void HaikuContentView::Post(std::unique_ptr<Event> event) {
  if (!ui_task_runner_ || event_sink_.is_null())
    return;
  ui_task_runner_->PostTask(FROM_HERE,
                            base::BindOnce(event_sink_, std::move(event)));
}

void HaikuContentView::DispatchMouse(EventType type,
                                     BPoint where,
                                     int32 changed_button) {
  int32 buttons = 0;
  int32 modifiers = 0;
  ReadInputState(this, &buttons, &modifiers);

  const gfx::Point location = ToPoint(where);
  // root_location is expected in screen space, and ConvertToScreen is safe
  // here because the window is locked while it dispatches to us.
  const gfx::Point root_location = ToPoint(ConvertToScreen(where));
  auto event = std::make_unique<MouseEvent>(
      type, location, root_location, EventTimeForNow(),
      EventFlagsFromHaiku(modifiers, buttons), changed_button);

  if (type == ET_MOUSE_PRESSED) {
    int32 clicks = 1;
    BWindow* window = Window();
    BMessage* message = window != nullptr ? window->CurrentMessage() : nullptr;
    if (message != nullptr)
      message->FindInt32("clicks", &clicks);
    if (clicks > 1)
      event->SetClickCount(clicks > 2 ? 3 : 2);
  }

  Post(std::move(event));
}

void HaikuContentView::MouseDown(BPoint where) {
  int32 buttons = 0;
  int32 modifiers = 0;
  ReadInputState(this, &buttons, &modifiers);

  // Keep receiving moves once a button is held, so that drags outside the view
  // -- text selection, scrollbar drags -- still reach the renderer.
  SetMouseEventMask(B_POINTER_EVENTS, 0);

  MakeFocus(true);
  // Haiku reports every button that is down, not the one that changed.
  const int32 pressed = buttons & ~held_buttons_;
  held_buttons_ = buttons;
  DispatchMouse(ET_MOUSE_PRESSED, where,
                ButtonFlag(pressed != 0 ? pressed : buttons));
}

void HaikuContentView::MouseUp(BPoint where) {
  // The message names only the buttons still down. The one released has to be
  // told from the ones that were: a middle click reported as a left release
  // never opens its link.
  int32 buttons = 0;
  int32 modifiers = 0;
  ReadInputState(this, &buttons, &modifiers);
  const int32 released = held_buttons_ & ~buttons;
  held_buttons_ = buttons;
  DispatchMouse(ET_MOUSE_RELEASED, where,
                released != 0 ? ButtonFlag(released) : EF_LEFT_MOUSE_BUTTON);
}

void HaikuContentView::MouseMoved(BPoint where,
                                  uint32 transit,
                                  const BMessage* dragged) {
  int32 buttons = 0;
  int32 modifiers = 0;
  ReadInputState(this, &buttons, &modifiers);

  EventType type = ET_MOUSE_MOVED;
  if (transit == B_ENTERED_VIEW)
    type = ET_MOUSE_ENTERED;
  else if (transit == B_EXITED_VIEW)
    type = ET_MOUSE_EXITED;
  else if (buttons != 0)
    type = ET_MOUSE_DRAGGED;

  DispatchMouse(type, where, EF_NONE);
}

void HaikuContentView::DispatchKey(EventType type,
                                   const char* bytes,
                                   int32 num_bytes) {
  int32 raw_char = 0;
  int32 raw_key = 0;
  int32 modifiers = 0;
  BWindow* window = Window();
  BMessage* message = window != nullptr ? window->CurrentMessage() : nullptr;
  if (message != nullptr) {
    message->FindInt32("raw_char", &raw_char);
    message->FindInt32("key", &raw_key);
    message->FindInt32("modifiers", &modifiers);
  }

  const int flags = EventFlagsFromHaiku(modifiers, 0);
  KeyboardCode key_code = KeyboardCodeFromHaiku(raw_char, raw_key);

  // One event per key, and the DomCode and DomKey only when the keymap
  // produced a character.
  //
  // Two mistakes were made here before this shape settled. Posting a separate
  // character event on top of the keystroke made Blink see three keypresses
  // for one key and insert nothing: InputMethodMinimal already calls
  // InsertChar() from the keystroke event, so the extra event is not just
  // redundant, it is wrong. And filling in a DomCode and DomKey for keys with
  // no character -- deriving them from the key code for everything -- stopped
  // keydown reaching the page at all. Leaving both NONE there keeps the path
  // that works.
  DomCode dom_code = DomCode::NONE;
  DomKey dom_key = DomKey::NONE;
  char16_t character = 0;

  // The character is skipped while a shortcut modifier is held, so that Alt+C
  // does not also type a "c", and for the control range, so that Return and
  // Backspace stay commands.
  if (bytes != nullptr && num_bytes > 0 &&
      (flags & (EF_CONTROL_DOWN | EF_ALT_DOWN | EF_COMMAND_DOWN)) == 0) {
    const std::u16string text =
        base::UTF8ToUTF16(std::string(bytes, static_cast<size_t>(num_bytes)));
    if (!text.empty() && text[0] >= 0x20 && text[0] != 0x7f)
      character = text[0];
  }
  if (character != 0) {
    dom_key = DomKey::FromCharacter(character);
    dom_code = UsLayoutKeyboardCodeToDomCode(key_code);
    if (key_code == VKEY_UNKNOWN)
      key_code = DomCodeToUsLayoutNonLocatedKeyboardCode(dom_code);
  }

  // Nothing is printed here, and nothing about a key press may be. This line
  // used to log `char=` for every key, which put whatever was being typed --
  // passwords included -- into stderr, and from there into any file stderr
  // was pointed at. It survived because it was written while proving that
  // keys arrived at all, and a debug print that names its own payload is
  // exactly the kind that has to be deleted rather than quieted.

  Post(std::make_unique<KeyEvent>(type, key_code, dom_code, flags, dom_key,
                                  EventTimeForNow()));
}

void HaikuContentView::KeyDown(const char* bytes, int32 num_bytes) {
  DispatchKey(ET_KEY_PRESSED, bytes, num_bytes);
}

void HaikuContentView::KeyUp(const char* bytes, int32 num_bytes) {
  DispatchKey(ET_KEY_RELEASED, bytes, num_bytes);
}

void HaikuContentView::DispatchWheel(BMessage* message) {
  float delta_x = 0.0f;
  float delta_y = 0.0f;
  message->FindFloat("be:wheel_delta_x", &delta_x);
  message->FindFloat("be:wheel_delta_y", &delta_y);
  if (delta_x == 0.0f && delta_y == 0.0f)
    return;

  BPoint where;
  uint32 buttons = 0;
  GetMouse(&where, &buttons, false);

  // Haiku reports a positive delta when scrolling down; Chromium's offset is
  // positive when the content scrolls up, so both axes are negated.
  const int offset_x =
      -static_cast<int>(delta_x * MouseWheelEvent::kWheelDelta);
  const int offset_y =
      -static_cast<int>(delta_y * MouseWheelEvent::kWheelDelta);

  const gfx::Point location = ToPoint(where);
  const gfx::Point root_location = ToPoint(ConvertToScreen(where));
  Post(std::make_unique<MouseWheelEvent>(
      gfx::Vector2d(offset_x, offset_y), location, root_location,
      EventTimeForNow(),
      EventFlagsFromHaiku(modifiers(), static_cast<int32>(buttons)), EF_NONE));
}

void HaikuContentView::DispatchInputMethod(BMessage* message) {
  if (!ui_task_runner_ || ime_sink_.is_null())
    return;

  HaikuImeEvent event;
  if (message->FindInt32("be:opcode", &event.opcode) != B_OK)
    return;
  bool direct = false;
  if (message->FindBool("koreanime:direct", &direct) == B_OK && direct)
    return;  // plain key presses for views that take no input method events
  const char* text = nullptr;
  if (message->FindString("be:string", &text) == B_OK && text != nullptr)
    event.text = base::UTF8ToUTF16(text);
  bool value = false;
  if (message->FindBool("be:confirmed", &value) == B_OK)
    event.confirmed = value;
  if (message->FindBool("koreanime:key", &value) == B_OK) {
    event.marks_keys = true;
    event.from_key = value;
  }
  message->FindMessenger("be:reply_to", &event.reply_to);
  // Runs on the looper with the window locked, so the view can say where it
  // is (see HaikuImeEvent::view_origin_x).
  const BPoint origin = ConvertToScreen(B_ORIGIN);
  event.view_origin_x = origin.x;
  event.view_origin_y = origin.y;

  ui_task_runner_->PostTask(FROM_HERE, base::BindOnce(ime_sink_, event));
}

void HaikuContentView::MessageReceived(BMessage* message) {
  if (message->what == B_MOUSE_WHEEL_CHANGED) {
    DispatchWheel(message);
    return;
  }
  if (message->what == B_INPUT_METHOD_EVENT) {
    DispatchInputMethod(message);
    return;
  }
  BView::MessageReceived(message);
}

void HaikuContentView::FrameResized(float width, float height) {
  BView::FrameResized(width, height);

  if (!ui_task_runner_ || bounds_sink_.is_null())
    return;

  // Safe to read the window here: FrameResized runs on the looper thread with
  // the window already locked.
  BWindow* window = Window();
  const BRect frame =
      window != nullptr ? window->Frame() : BRect(0, 0, width, height);
  const gfx::Rect bounds(static_cast<int>(frame.left),
                         static_cast<int>(frame.top),
                         static_cast<int>(width) + 1,
                         static_cast<int>(height) + 1);

  ui_task_runner_->PostTask(FROM_HERE,
                            base::BindOnce(bounds_sink_, bounds));
}

namespace {

// Watches for clipboard changes made by other applications. Haiku delivers
// B_CLIPBOARD_CHANGED to a BMessenger, which needs a BHandler on a running
// looper, so this owns a small looper of its own rather than borrowing the
// BApplication's, which lives on another thread and is not ours to extend.
//
// This lived in haiku_clipboard.cc until it was found to be what killed
// content_shell on the first screenshot: `screenshot` sends the application a
// scripting message, BLooper::resolve_specifier() answers it by asking
// BApplication::WindowAt(), and _WindowAt() dynamic_casts every looper in
// Haiku's global list -- including this one, whose typeinfo pointer was null
// because the ozone target is built with -fno-rtti.
class ClipboardChangeWatcher : public BLooper {
 public:
  explicit ClipboardChangeWatcher(base::RepeatingClosure on_changed)
      : BLooper("rchromium clipboard watcher"),
        ui_task_runner_(base::SingleThreadTaskRunner::GetCurrentDefault()),
        on_changed_(std::move(on_changed)) {
    Run();
    if (be_clipboard != nullptr)
      be_clipboard->StartWatching(BMessenger(this));
  }

  void Stop() {
    if (be_clipboard != nullptr)
      be_clipboard->StopWatching(BMessenger(this));
    PostMessage(B_QUIT_REQUESTED);
  }

  void MessageReceived(BMessage* message) override {
    if (message->what == B_CLIPBOARD_CHANGED) {
      ui_task_runner_->PostTask(FROM_HERE, on_changed_);
      return;
    }
    BLooper::MessageReceived(message);
  }

 private:
  scoped_refptr<base::SingleThreadTaskRunner> ui_task_runner_;
  base::RepeatingClosure on_changed_;
};

}  // namespace

BLooper* CreateClipboardChangeWatcher(base::RepeatingClosure on_changed) {
  return new ClipboardChangeWatcher(std::move(on_changed));
}

void StopClipboardChangeWatcher(BLooper* watcher) {
  static_cast<ClipboardChangeWatcher*>(watcher)->Stop();
}

namespace {

// The toolbar. Icon-only Back, Forward and Reload, then the address field.
//
// Drawn with BControlLook rather than with BButtons carrying bitmaps: it is
// what the rest of Haiku draws its arrows and button frames with, so the
// result follows the user's colour scheme and decorator instead of shipping
// artwork that would look wrong under half of them. It is also why there is
// no icon file to install.
constexpr uint32 kMsgBack = 'rchB';
constexpr uint32 kMsgForward = 'rchF';
constexpr uint32 kMsgReloadStop = 'rchR';
constexpr uint32 kMsgGo = 'rchG';
constexpr uint32 kMsgAddBookmark = 'rchA';
constexpr uint32 kMsgOpenBookmarks = 'rchL';
constexpr uint32 kMsgShowBookmarks = 'rchK';
constexpr uint32 kMsgShowHistory = 'rchH';
constexpr uint32 kMsgShowDownloads = 'rchD';
constexpr uint32 kMsgInstall = 'rchI';
constexpr uint32 kMsgExtensionAction = 'rchX';
constexpr uint32 kMsgNewWindow = 'rchN';
constexpr uint32 kMsgAddressEdited = 'rchE';
constexpr uint32 kMsgSuggestionPicked = 'rchP';
constexpr uint32 kMsgDefaultBrowser = 'rchY';
constexpr uint32 kMsgFocusAddress = 'rchU';
constexpr uint32 kMsgShowPasskeys = 'rchQ';

constexpr float kChromeHeight = 30.0f;
constexpr float kButtonSize = 24.0f;
constexpr float kPadding = 3.0f;

const char kChromeViewName[] = "rchromium chrome";

class ChromeButton : public BView {
 public:
  enum class Glyph { kBack, kForward, kReload, kStop, kStar, kList, kInstall };

  ChromeButton(BRect frame, const char* name, Glyph glyph, uint32 what)
      : BView(frame, name, B_FOLLOW_LEFT | B_FOLLOW_TOP, B_WILL_DRAW),
        glyph_(glyph),
        what_(what) {
    SetViewUIColor(B_PANEL_BACKGROUND_COLOR);
  }

  void SetGlyph(Glyph glyph) {
    if (glyph_ == glyph)
      return;
    glyph_ = glyph;
    Invalidate();
  }

  void SetEnabled(bool enabled) {
    if (enabled_ == enabled)
      return;
    enabled_ = enabled;
    Invalidate();
  }

  // Drawn pressed in while set: the star on a page that is bookmarked.
  void SetLatched(bool latched) {
    if (latched_ == latched)
      return;
    latched_ = latched;
    Invalidate();
  }

  void Draw(BRect update_rect) override {
    const rgb_color base = ui_color(B_PANEL_BACKGROUND_COLOR);
    BRect rect = Bounds();
    uint32 flags = 0;
    if (!enabled_)
      flags |= BControlLook::B_DISABLED;
    if (pressed_ || latched_)
      flags |= BControlLook::B_ACTIVATED;

    be_control_look->DrawButtonFrame(this, rect, update_rect, base, base,
                                     flags);
    be_control_look->DrawButtonBackground(this, rect, update_rect, base,
                                          flags);

    // rect has been inset by the frame and background passes; centre the
    // glyph in what is left.
    switch (glyph_) {
      case Glyph::kBack:
        DrawArrow(rect, base, flags, false);
        break;
      case Glyph::kForward:
        DrawArrow(rect, base, flags, true);
        break;
      case Glyph::kReload:
        DrawReload(rect, base, flags);
        break;
      case Glyph::kStop:
        DrawStop(rect, base, flags);
        break;
      case Glyph::kInstall:
        DrawInstall(rect, base, flags);
        break;
      case Glyph::kStar:
        DrawStar(rect, base, flags);
        break;
      case Glyph::kList:
        DrawList(rect, base, flags);
        break;
    }
  }

  void MouseDown(BPoint where) override {
    if (!enabled_)
      return;
    pressed_ = true;
    SetMouseEventMask(B_POINTER_EVENTS, B_LOCK_WINDOW_FOCUS);
    Invalidate();
  }

  void MouseUp(BPoint where) override {
    if (!pressed_)
      return;
    pressed_ = false;
    Invalidate();
    if (enabled_ && Bounds().Contains(where) && Window() != nullptr)
      Window()->PostMessage(what_, Parent());
  }

 private:
  // Back and forward, as Chrome draws them: Material's "arrow_back" on the
  // 24-unit grid, a shaft from x 20 to 7.83 two units thick and a head whose
  // arms run to (12, 4) and (12, 20); forward is its mirror image.
  void DrawArrow(BRect rect, const rgb_color& base, uint32 flags,
                 bool forward) {
    PushState();
    SetHighColor(Ink(base, flags));
    SetFlags(Flags() | B_SUBPIXEL_PRECISE);
    const float box = std::min(rect.Width(), rect.Height()) * 0.9f;
    const float k = box / 24.0f;
    const BPoint origin(rect.left + (rect.Width() - box) / 2.0f,
                        rect.top + (rect.Height() - box) / 2.0f);
    auto at = [&](float x, float y) {
      return BPoint(origin.x + (forward ? 24.0f - x : x) * k, origin.y + y * k);
    };
    BPoint arrow[9] = {at(20.0f, 11.0f),  at(7.83f, 11.0f), at(13.42f, 5.41f),
                       at(12.0f, 4.0f),   at(4.0f, 12.0f),  at(12.0f, 20.0f),
                       at(13.41f, 18.59f), at(7.83f, 13.0f), at(20.0f, 13.0f)};
    FillPolygon(arrow, 9);
    PopState();
  }

  // Reload, drawn as Chrome draws it (Material's "refresh", 24-unit grid):
  // a ring of radius 6 to 8 around (12, 12) that runs clockwise from just
  // below three o'clock round to half past one, and a right-angled arrow head
  // with corners (13, 11), (20, 11) and (20, 4) closing the gap at the top
  // right. There is no BControlLook primitive for it, so it is filled here.
  void DrawReload(BRect rect, const rgb_color& base, uint32 flags) {
    PushState();
    SetHighColor(Ink(base, flags));
    SetFlags(Flags() | B_SUBPIXEL_PRECISE);

    // The 24-unit grid scaled to most of the button; the glyph itself spans
    // the middle 16 units, as large as the back and forward arrows look.
    const float box = std::min(rect.Width(), rect.Height()) * 0.9f;
    const float k = box / 24.0f;
    const BPoint origin(rect.left + (rect.Width() - box) / 2.0f,
                        rect.top + (rect.Height() - box) / 2.0f);
    auto at = [&](float x, float y) {
      return BPoint(origin.x + x * k, origin.y + y * k);
    };

    // The ring: outer edge forward, inner edge back. Screen angles grow
    // clockwise (y points down); 14 to 315 degrees leaves the gap at the
    // upper right.
    const float kFrom = 14.0f, kTo = 315.0f;
    const int kSteps = 48;
    BPoint ring[2 * (kSteps + 1)];
    for (int i = 0; i <= kSteps; i++) {
      const double a = (kFrom + (kTo - kFrom) * i / kSteps) * 3.14159265358979 / 180.0;
      ring[i] = at(12.0f + 8.0f * static_cast<float>(cos(a)),
                   12.0f + 8.0f * static_cast<float>(sin(a)));
      ring[2 * kSteps + 1 - i] = at(12.0f + 6.0f * static_cast<float>(cos(a)),
                                    12.0f + 6.0f * static_cast<float>(sin(a)));
    }
    FillPolygon(ring, 2 * (kSteps + 1));

    BPoint head[3] = {at(13.0f, 11.0f), at(20.0f, 11.0f), at(20.0f, 4.0f)};
    FillPolygon(head, 3);
    PopState();
  }

  // Install. An arrow into a tray -- the same idea as Chrome's install icon
  // and the usual "put this on the system" glyph, drawn rather than shipped as
  // a bitmap so it follows the control colour like every other button here.
  void DrawInstall(BRect rect, const rgb_color& base, uint32 flags) {
    const float w = rect.Width();
    const float cx = rect.left + w / 2.0f;
    const float top = rect.top + w * 0.18f;
    const float stem_bottom = rect.top + w * 0.55f;
    const float head = w * 0.17f;
    const float tray = rect.top + w * 0.78f;
    const float inset = w * 0.20f;

    SetHighColor(tint_color(base, flags == 0 ? B_DARKEN_4_TINT
                                             : B_DARKEN_MAX_TINT));
    SetPenSize(1.6f);
    // Shaft.
    StrokeLine(BPoint(cx, top), BPoint(cx, stem_bottom));
    // Arrow head.
    StrokeLine(BPoint(cx - head, stem_bottom - head),
               BPoint(cx, stem_bottom));
    StrokeLine(BPoint(cx + head, stem_bottom - head),
               BPoint(cx, stem_bottom));
    // Tray.
    StrokeLine(BPoint(rect.left + inset, tray),
               BPoint(rect.right - inset, tray));
    SetPenSize(1.0f);
  }

  // Add-bookmark. A five-pointed star, computed rather than drawn from a
  // table so it scales with the button.
  void DrawStar(BRect rect, const rgb_color& base, uint32 flags) {
    PushState();
    // The star keeps the glyph colour when the page is bookmarked: the
    // pressed-in button already says so, and a gold star on the darker
    // pressed face could hardly be seen.
    SetHighColor(Ink(base, flags));
    const BPoint center(rect.left + rect.Width() / 2.0f,
                        rect.top + rect.Height() / 2.0f);
    const float outer = std::min(rect.Width(), rect.Height()) * 0.34f;
    const float inner = outer * 0.42f;
    BPoint points[10];
    for (int i = 0; i < 10; ++i) {
      // Start at -90 degrees so a point is at the top.
      const double angle = (-90.0 + i * 36.0) * 3.14159265358979 / 180.0;
      const float radius = (i % 2 == 0) ? outer : inner;
      points[i] = BPoint(center.x + radius * static_cast<float>(cos(angle)),
                         center.y + radius * static_cast<float>(sin(angle)));
    }
    // Filled when the page is bookmarked, an outline when it is not, as
    // other browsers do.
    if (latched_) {
      FillPolygon(points, 10);
    } else {
      SetFlags(Flags() | B_SUBPIXEL_PRECISE);
      SetLineMode(B_ROUND_CAP, B_ROUND_JOIN);
      SetPenSize(std::max(1.0f, outer * 0.14f));
      StrokePolygon(points, 10, true);
    }
    PopState();
  }

  // Open the bookmark list. Three stacked rules, the usual list glyph.
  void DrawList(BRect rect, const rgb_color& base, uint32 flags) {
    PushState();
    SetHighColor(Ink(base, flags));
    SetPenSize(2.0f);
    BRect inner = rect;
    inner.InsetBy(rect.Width() * 0.22f, rect.Height() * 0.26f);
    const float step = inner.Height() / 2.0f;
    for (int i = 0; i < 3; ++i) {
      const float y = inner.top + i * step;
      StrokeLine(BPoint(inner.left, y), BPoint(inner.right, y));
    }
    PopState();
  }

  static rgb_color Ink(const rgb_color& base, uint32 flags) {
    return (flags & BControlLook::B_DISABLED) != 0
               ? tint_color(base, B_DARKEN_2_TINT)
               : tint_color(base, B_DARKEN_MAX_TINT);
  }

  void DrawStop(BRect rect, const rgb_color& base, uint32 flags) {
    PushState();
    rgb_color ink = tint_color(base, B_DARKEN_MAX_TINT);
    if ((flags & BControlLook::B_DISABLED) != 0)
      ink = tint_color(base, B_DARKEN_2_TINT);
    SetHighColor(ink);
    SetPenSize(2.0f);
    BRect x = rect;
    x.InsetBy(rect.Width() * 0.28f, rect.Height() * 0.28f);
    StrokeLine(BPoint(x.left, x.top), BPoint(x.right, x.bottom));
    StrokeLine(BPoint(x.left, x.bottom), BPoint(x.right, x.top));
    PopState();
  }

  Glyph glyph_;
  uint32 what_;
  bool enabled_ = false;
  bool pressed_ = false;
  bool latched_ = false;
};

// ------------------------------------------------------------------ bookmarks

struct Bookmark {
  time_t when = 0;
  std::string url;
  std::string title;
};

// Bookmarks on disk, one per line, as
// "<unix seconds>\t<url>\t<title>". A settings *file* rather than a BFS
// attribute directory: this has to survive being copied off a BFS volume,
// which is how the whole port is backed up, and attributes do not.
//
// Tabs and newlines in a title are replaced with spaces on the way in. A
// title containing a tab is not worth a quoting scheme that would make the
// file unreadable in a text editor.
// Bookmarks and history are both one of these; history is capped.
class UrlStore {
 public:
  static UrlStore& Bookmarks() {
    static UrlStore* instance = new UrlStore("bookmarks", 0);
    return *instance;
  }

  static UrlStore& History() {
    static UrlStore* instance = new UrlStore("history", 5000);
    return *instance;
  }

  void Add(const std::string& url, const std::string& title) {
    if (url.empty())
      return;
    Bookmark entry;
    entry.when = time(nullptr);
    entry.url = Sanitise(url);
    entry.title = Sanitise(title.empty() ? url : title);

    BAutolock guard(lock_);
    EnsureLoaded();
    // Adding a page again moves it to now rather than adding a duplicate.
    for (size_t i = 0; i < items_.size(); ++i) {
      if (items_[i].url == entry.url) {
        items_.erase(items_.begin() + i);
        break;
      }
    }
    items_.push_back(entry);
    if (limit_ > 0 && items_.size() > limit_)
      items_.erase(items_.begin(), items_.end() - limit_);
    Save();
  }

  // Gives the page its title once the page has one, without moving it.
  void SetTitle(const std::string& url, const std::string& title) {
    if (url.empty() || title.empty())
      return;
    const std::string key = Sanitise(url);
    const std::string clean = Sanitise(title);
    BAutolock guard(lock_);
    EnsureLoaded();
    for (size_t i = items_.size(); i-- > 0;) {
      if (items_[i].url == key) {
        if (items_[i].title != clean) {
          items_[i].title = clean;
          Save();
        }
        return;
      }
    }
  }

  // True when `url` is the most recently added page.
  bool IsLatest(const std::string& url) {
    const std::string key = Sanitise(url);
    BAutolock guard(lock_);
    EnsureLoaded();
    return !items_.empty() && items_.back().url == key;
  }

  void Clear() {
    BAutolock guard(lock_);
    loaded_ = true;
    items_.clear();
    Save();
  }

  bool Contains(const std::string& url) {
    if (url.empty())
      return false;
    const std::string key = Sanitise(url);
    BAutolock guard(lock_);
    EnsureLoaded();
    for (size_t i = 0; i < items_.size(); ++i) {
      if (items_[i].url == key)
        return true;
    }
    return false;
  }

  void Remove(const std::string& url) {
    const std::string key = Sanitise(url);
    BAutolock guard(lock_);
    EnsureLoaded();
    for (size_t i = 0; i < items_.size(); ++i) {
      if (items_[i].url == key) {
        items_.erase(items_.begin() + i);
        Save();
        return;
      }
    }
  }

  std::vector<Bookmark> All() {
    BAutolock guard(lock_);
    EnsureLoaded();
    return items_;
  }

 private:
  UrlStore(const char* file_name, size_t limit)
      : lock_("rchromium url store"), file_name_(file_name), limit_(limit) {}

  static std::string Sanitise(const std::string& text) {
    std::string out = text;
    for (size_t i = 0; i < out.size(); ++i) {
      if (out[i] == '\t' || out[i] == '\n' || out[i] == '\r')
        out[i] = ' ';
    }
    return out;
  }

  bool SettingsPath(BPath* path) const {
    if (find_directory(B_USER_SETTINGS_DIRECTORY, path) != B_OK)
      return false;
    if (path->Append("RChromium") != B_OK)
      return false;
    create_directory(path->Path(), 0755);
    return path->Append(file_name_) == B_OK;
  }

  void EnsureLoaded() {
    if (loaded_)
      return;
    loaded_ = true;

    BPath path;
    if (!SettingsPath(&path))
      return;
    BFile file(path.Path(), B_READ_ONLY);
    if (file.InitCheck() != B_OK)
      return;
    off_t size = 0;
    if (file.GetSize(&size) != B_OK || size <= 0)
      return;
    std::string text(static_cast<size_t>(size), '\0');
    if (file.Read(&text[0], text.size()) != static_cast<ssize_t>(text.size()))
      return;

    size_t start = 0;
    while (start < text.size()) {
      size_t end = text.find('\n', start);
      if (end == std::string::npos)
        end = text.size();
      ParseLine(text.substr(start, end - start));
      start = end + 1;
    }
  }

  void ParseLine(const std::string& line) {
    const size_t first = line.find('\t');
    if (first == std::string::npos)
      return;
    const size_t second = line.find('\t', first + 1);
    if (second == std::string::npos)
      return;
    Bookmark entry;
    entry.when = static_cast<time_t>(atoll(line.substr(0, first).c_str()));
    entry.url = line.substr(first + 1, second - first - 1);
    entry.title = line.substr(second + 1);
    if (!entry.url.empty())
      items_.push_back(entry);
  }

  void Save() {
    BPath path;
    if (!SettingsPath(&path))
      return;
    BFile file(path.Path(), B_WRITE_ONLY | B_CREATE_FILE | B_ERASE_FILE);
    if (file.InitCheck() != B_OK)
      return;
    for (size_t i = 0; i < items_.size(); ++i) {
      char header[32];
      snprintf(header, sizeof(header), "%lld\t",
               static_cast<long long>(items_[i].when));
      std::string line = header + items_[i].url + "\t" + items_[i].title + "\n";
      file.Write(line.data(), line.size());
    }
  }

  BLocker lock_;
  const char* file_name_;
  size_t limit_;
  std::vector<Bookmark> items_;
  bool loaded_ = false;
};

// "Today", "Yesterday", or the date. Grouping is by local calendar day, which
// is what a person means by it, not by 24-hour buckets from now.
std::string DateGroupLabel(time_t when) {
  const time_t now = time(nullptr);
  struct tm entry;
  struct tm today;
  struct tm yesterday;
  const time_t a_day_ago = now - 24 * 60 * 60;
  if (localtime_r(&when, &entry) == nullptr ||
      localtime_r(&now, &today) == nullptr ||
      localtime_r(&a_day_ago, &yesterday) == nullptr) {
    return "Bookmarks";
  }
  if (entry.tm_year == today.tm_year && entry.tm_yday == today.tm_yday)
    return "Today";
  if (entry.tm_year == yesterday.tm_year && entry.tm_yday == yesterday.tm_yday)
    return "Yesterday";
  char buf[32];
  strftime(buf, sizeof(buf), "%Y-%m-%d", &entry);
  return buf;
}

bool ContainsNoCase(const std::string& haystack, const std::string& needle) {
  if (needle.empty())
    return true;
  if (needle.size() > haystack.size())
    return false;
  for (size_t i = 0; i + needle.size() <= haystack.size(); ++i) {
    size_t j = 0;
    while (j < needle.size() &&
           tolower(static_cast<unsigned char>(haystack[i + j])) ==
               tolower(static_cast<unsigned char>(needle[j]))) {
      ++j;
    }
    if (j == needle.size())
      return true;
  }
  return false;
}

class BookmarkItem : public BStringItem {
 public:
  BookmarkItem(const std::string& label, const std::string& url)
      : BStringItem(label.c_str(), 1, true), url_(url) {}

  const std::string& url() const { return url_; }

 private:
  std::string url_;
};

constexpr uint32 kMsgBookmarkSearch = 'rchS';
constexpr uint32 kMsgBookmarkOpen = 'rchO';
constexpr uint32 kMsgHistoryClear = 'rchC';

// The bookmarks window, and with `history` set the history window: the same
// date-grouped, searchable list over a different store, with the time of
// each visit and a button that clears it.
class BookmarksWindow : public BWindow {
 public:
  BookmarksWindow(HaikuBrowserChromeClient* client, bool history)
      : BWindow(BRect(120, 120, 620, 520), history ? "History" : "Bookmarks",
                B_TITLED_WINDOW, B_ASYNCHRONOUS_CONTROLS),
        client_(client),
        store_(history ? &UrlStore::History() : &UrlStore::Bookmarks()),
        history_(history) {
    BRect bounds = Bounds();
    // The window is drawn in the panel colour; without a background view
    // the space around the controls would be left undrawn.
    BView* background =
        new BView(bounds, "background", B_FOLLOW_ALL_SIDES, B_WILL_DRAW);
    background->SetViewUIColor(B_PANEL_BACKGROUND_COLOR);
    AddChild(background);

    float list_bottom = bounds.bottom - kPadding;
    if (history_) {
      BButton* clear = new BButton(BRect(0, 0, 10, 10), "clear",
                                   "Clear history" B_UTF8_ELLIPSIS,
                                   new BMessage(kMsgHistoryClear),
                                   B_FOLLOW_RIGHT | B_FOLLOW_BOTTOM);
      clear->ResizeToPreferred();
      clear->MoveTo(bounds.right - kPadding - clear->Bounds().Width(),
                    bounds.bottom - kPadding - clear->Bounds().Height());
      background->AddChild(clear);
      list_bottom = clear->Frame().top - kPadding;
    }

    BRect search_frame(kPadding, kPadding, bounds.right - kPadding,
                       kPadding + 22);
    search_ = new BTextControl(search_frame, "search", nullptr, "",
                               new BMessage(kMsgBookmarkSearch),
                               B_FOLLOW_LEFT_RIGHT | B_FOLLOW_TOP);
    search_->SetDivider(0.0f);
    search_->SetModificationMessage(new BMessage(kMsgBookmarkSearch));
    background->AddChild(search_);

    BRect list_frame(kPadding, search_frame.bottom + kPadding,
                     bounds.right - kPadding - B_V_SCROLL_BAR_WIDTH,
                     list_bottom);
    list_ = new BOutlineListView(list_frame, "pages", B_SINGLE_SELECTION_LIST,
                                 B_FOLLOW_ALL_SIDES);
    list_->SetInvocationMessage(new BMessage(kMsgBookmarkOpen));
    background->AddChild(new BScrollView("scroller", list_, B_FOLLOW_ALL_SIDES,
                                         0, false, true));

    Rebuild();
  }

  bool QuitRequested() override {
    Hide();
    return false;
  }

  void MessageReceived(BMessage* message) override {
    switch (message->what) {
      case kMsgBookmarkSearch:
        Rebuild();
        return;
      case kMsgBookmarkOpen:
        OpenSelection();
        return;
      case kMsgHistoryClear: {
        BAlert* alert = new BAlert("clear history",
                                   "Clear the whole browsing history?",
                                   "Cancel", "Clear", nullptr,
                                   B_WIDTH_AS_USUAL, B_WARNING_ALERT);
        alert->SetShortcut(0, B_ESCAPE);
        if (alert->Go() == 1) {
          store_->Clear();
          Rebuild();
        }
        return;
      }
      default:
        BWindow::MessageReceived(message);
    }
  }

  void Refresh() {
    if (!Lock())
      return;
    Rebuild();
    Unlock();
  }

 private:
  void OpenSelection() {
    const int32 index = list_->CurrentSelection();
    if (index < 0)
      return;
    BookmarkItem* item = dynamic_cast<BookmarkItem*>(list_->ItemAt(index));
    if (item != nullptr)
      client_->OnNavigate(item->url());
  }

  static bool Newer(const Bookmark& a, const Bookmark& b) {
    return a.when > b.when;
  }

  void Rebuild() {
    search_->SetTarget(this);
    list_->SetTarget(this);

    while (BListItem* item = list_->RemoveItem(int32(0)))
      delete item;

    std::vector<Bookmark> entries = store_->All();
    std::sort(entries.begin(), entries.end(), Newer);

    const std::string query =
        search_->Text() != nullptr ? std::string(search_->Text()) : "";

    std::string open_group;
    for (size_t i = 0; i < entries.size(); ++i) {
      const Bookmark& entry = entries[i];
      if (!ContainsNoCase(entry.title, query) &&
          !ContainsNoCase(entry.url, query)) {
        continue;
      }
      const std::string group = DateGroupLabel(entry.when);
      if (group != open_group) {
        // Expanded by default: the third argument is `expanded`, and passing
        // false left every date group collapsed, so opening the window showed
        // only a lone "Today" row and no bookmarks until the user clicked it.
        list_->AddItem(new BStringItem(group.c_str(), 0, true));
        open_group = group;
      }
      std::string label =
          entry.title.empty() ? entry.url : entry.title + "  -  " + entry.url;
      if (history_) {
        char clock[16];
        struct tm local;
        if (localtime_r(&entry.when, &local) != nullptr &&
            strftime(clock, sizeof(clock), "%H:%M", &local) > 0) {
          label = std::string(clock) + "  " + label;
        }
      }
      list_->AddItem(new BookmarkItem(label, entry.url));
    }
  }

  HaikuBrowserChromeClient* client_;
  UrlStore* store_;
  bool history_;
  BTextControl* search_ = nullptr;
  BOutlineListView* list_ = nullptr;
};

// One extension's action: its icon, with the badge text on a coloured plate
// across the bottom right, as Chrome draws it. A click goes to the toolbar as
// kMsgExtensionAction carrying the extension's ID.
class ExtensionActionButton : public BView {
 public:
  ExtensionActionButton(const std::string& id)
      : BView(BRect(0, 0, kButtonSize - 1, kButtonSize - 1), id.c_str(),
              B_FOLLOW_LEFT | B_FOLLOW_TOP, B_WILL_DRAW),
        id_(id) {
    SetViewUIColor(B_PANEL_BACKGROUND_COLOR);
  }

  ~ExtensionActionButton() override { delete icon_; }

  const std::string& id() const { return id_; }

  void Set(const std::string& title,
           const uint32_t* argb,
           int width,
           int height,
           const std::string& badge,
           uint32_t badge_argb) {
    SetToolTip(title.c_str());
    delete icon_;
    icon_ = nullptr;
    if (argb != nullptr && width > 0 && height > 0) {
      // 0xAARRGGBB in memory on a little-endian machine is B, G, R, A:
      // B_RGBA32's own byte order.
      icon_ = new BBitmap(BRect(0, 0, width - 1, height - 1), B_RGBA32);
      const int row = width * 4;
      for (int y = 0; y < height; y++) {
        memcpy(static_cast<uint8*>(icon_->Bits()) + y * icon_->BytesPerRow(),
               argb + y * width, row);
      }
    }
    badge_ = badge;
    badge_color_ = {static_cast<uint8>((badge_argb >> 16) & 0xff),
                    static_cast<uint8>((badge_argb >> 8) & 0xff),
                    static_cast<uint8>(badge_argb & 0xff), 255};
    Invalidate();
  }

  void Draw(BRect update_rect) override {
    BRect rect = Bounds();
    SetHighUIColor(B_PANEL_BACKGROUND_COLOR);
    FillRect(rect);
    if (icon_ != nullptr) {
      BRect icon_rect(0, 0, 15, 15);
      icon_rect.OffsetTo((rect.Width() - 15) / 2, (rect.Height() - 15) / 2);
      SetDrawingMode(B_OP_ALPHA);
      SetBlendingMode(B_PIXEL_ALPHA, B_ALPHA_OVERLAY);
      DrawBitmap(icon_, icon_->Bounds(), icon_rect, B_FILTER_BITMAP_BILINEAR);
      SetDrawingMode(B_OP_COPY);
    }
    if (!badge_.empty()) {
      BFont font(be_bold_font);
      font.SetSize(8.0f);
      SetFont(&font);
      const float text_width = font.StringWidth(badge_.c_str());
      BRect plate(rect.right - text_width - 4, rect.bottom - 9, rect.right,
                  rect.bottom);
      if (plate.left < rect.left)
        plate.left = rect.left;
      SetHighColor(badge_color_);
      FillRoundRect(plate, 2, 2);
      SetHighColor(255, 255, 255);
      SetLowColor(badge_color_);
      DrawString(badge_.c_str(), BPoint(plate.left + 2, plate.bottom - 1));
    }
  }

  void MouseUp(BPoint where) override {
    if (!Bounds().Contains(where) || Window() == nullptr)
      return;
    BMessage message(kMsgExtensionAction);
    message.AddString("id", id_.c_str());
    Window()->PostMessage(&message, Parent());
  }

 private:
  std::string id_;
  BBitmap* icon_ = nullptr;
  std::string badge_;
  rgb_color badge_color_ = {200, 30, 30, 255};
};

// Esc in an empty address field puts the current page's URL back, so a
// field cleared by mistake does not stay empty until the next navigation.
class AddressEscapeFilter : public BMessageFilter {
 public:
  AddressEscapeFilter(BTextView* view, const std::string* url)
      : BMessageFilter(B_ANY_DELIVERY, B_ANY_SOURCE, B_KEY_DOWN),
        view_(view),
        url_(url) {}

  filter_result Filter(BMessage* message, BHandler** target) override {
    const char* bytes = nullptr;
    if (message->FindString("bytes", &bytes) != B_OK || bytes == nullptr ||
        bytes[0] != B_ESCAPE || bytes[1] != '\0')
      return B_DISPATCH_MESSAGE;
    if (view_->TextLength() != 0 || url_->empty())
      return B_DISPATCH_MESSAGE;
    view_->SetText(url_->c_str());
    view_->SelectAll();
    return B_SKIP_MESSAGE;
  }

 private:
  BTextView* view_;
  const std::string* url_;
};

void ShowDownloadsWindow();
void RunDefaultBrowserScript();

// Pages worth keeping in the history: not about:blank, data: or the like.
bool IsHistoryURL(const std::string& url) {
  return url.compare(0, 7, "http://") == 0 ||
         url.compare(0, 8, "https://") == 0 ||
         url.compare(0, 7, "file://") == 0;
}

// ---- Address suggestions -------------------------------------------------
//
// Pages from the history that match what is typed in the address field, in a
// list below it. Down and Up pick one, Return or a click opens it, Esc puts
// the typed text back.

// "https://www.example.com/" as people type it: without scheme and "www.".
std::string BareURL(const std::string& url) {
  std::string bare = url;
  const size_t scheme = bare.find("://");
  if (scheme != std::string::npos)
    bare.erase(0, scheme + 3);
  if (strncasecmp(bare.c_str(), "www.", 4) == 0)
    bare.erase(0, 4);
  return bare;
}

// The pages whose URL or title holds every word of `query`. URLs that start
// with it come first, then those with it in the host, then the rest; newest
// first within each.
std::vector<Bookmark> SuggestFromHistory(const std::string& query,
                                         size_t limit) {
  std::vector<std::string> words;
  size_t start = 0;
  while (start < query.size()) {
    size_t end = query.find(' ', start);
    if (end == std::string::npos)
      end = query.size();
    if (end > start)
      words.push_back(BareURL(query.substr(start, end - start)));
    start = end + 1;
  }
  std::vector<Bookmark> found[3];
  if (words.empty() || words[0].empty())
    return found[0];

  const std::vector<Bookmark> pages = UrlStore::History().All();
  for (size_t i = pages.size(); i-- > 0;) {
    const std::string bare = BareURL(pages[i].url);
    bool all = true;
    for (size_t w = 0; all && w < words.size(); ++w) {
      all = ContainsNoCase(bare, words[w]) ||
            ContainsNoCase(pages[i].title, words[w]);
    }
    if (!all)
      continue;
    int rank = 2;
    if (words.size() == 1) {
      if (strncasecmp(bare.c_str(), words[0].c_str(), words[0].size()) == 0)
        rank = 0;
      else if (ContainsNoCase(bare.substr(0, bare.find('/')), words[0]))
        rank = 1;
    }
    if (found[rank].size() < limit)
      found[rank].push_back(pages[i]);
  }
  for (int rank = 1; rank < 3; ++rank) {
    for (size_t i = 0; i < found[rank].size() && found[0].size() < limit; ++i)
      found[0].push_back(found[rank][i]);
  }
  return found[0];
}

class SuggestionItem : public BListItem {
 public:
  explicit SuggestionItem(const Bookmark& page) : page_(page) {}

  void Update(BView* owner, const BFont* font) override {
    BListItem::Update(owner, font);
    font_height height;
    font->GetHeight(&height);
    baseline_ = ceilf(height.ascent + height.leading / 2.0f) + 3.0f;
    SetHeight(baseline_ + ceilf(height.descent) + 3.0f);
  }

  void DrawItem(BView* owner, BRect frame, bool complete) override {
    const rgb_color back = ui_color(IsSelected()
                                        ? B_LIST_SELECTED_BACKGROUND_COLOR
                                        : B_LIST_BACKGROUND_COLOR);
    const rgb_color text = ui_color(IsSelected() ? B_LIST_SELECTED_ITEM_TEXT_COLOR
                                                 : B_LIST_ITEM_TEXT_COLOR);
    owner->SetHighColor(back);
    owner->SetLowColor(back);
    owner->FillRect(frame);

    BString url(page_.url.c_str());
    owner->TruncateString(&url, B_TRUNCATE_END, frame.Width() - 12.0f);
    BPoint at(frame.left + 6.0f, frame.top + baseline_);
    owner->SetHighColor(text);
    owner->DrawString(url.String(), at);

    // The title, dimmer, in what is left of the row.
    const float used = owner->StringWidth(url.String()) + 24.0f;
    if (page_.title.empty() || page_.title == page_.url ||
        frame.Width() - used < 60.0f)
      return;
    BString title(page_.title.c_str());
    owner->TruncateString(&title, B_TRUNCATE_END, frame.Width() - used - 6.0f);
    at.x += used - 6.0f;
    owner->SetHighColor(mix_color(text, back, 110));
    owner->DrawString(title.String(), at);
  }

 private:
  Bookmark page_;
  float baseline_ = 0.0f;
};

// Sends the toolbar the row that was clicked.
class SuggestionList : public BListView {
 public:
  SuggestionList(BRect frame, const BMessenger& target)
      : BListView(frame, "suggestions", B_SINGLE_SELECTION_LIST,
                  B_FOLLOW_ALL_SIDES),
        target_(target) {}

  void MouseDown(BPoint where) override {
    const int32 index = IndexOf(where);
    if (index < 0)
      return;
    Select(index);
    BMessage message(kMsgSuggestionPicked);
    message.AddInt32("index", index);
    target_.SendMessage(&message);
  }

 private:
  BMessenger target_;
};

// Takes no focus, so the address field keeps the keyboard.
class SuggestionWindow : public BWindow {
 public:
  explicit SuggestionWindow(const BMessenger& target)
      : BWindow(BRect(0, 0, 99, 99), "suggestions", B_BORDERED_WINDOW_LOOK,
                B_FLOATING_APP_WINDOW_FEEL,
                B_NOT_MOVABLE | B_NOT_CLOSABLE | B_NOT_ZOOMABLE |
                    B_NOT_MINIMIZABLE | B_NOT_RESIZABLE | B_AVOID_FOCUS |
                    B_ASYNCHRONOUS_CONTROLS) {
    list_ = new SuggestionList(Bounds(), target);
    AddChild(list_);
    // Starts the thread and drops the constructor's lock; still hidden.
    Run();
  }

  bool QuitRequested() override { return false; }

  // `field` is the address field's frame on the screen.
  void ShowPages(const std::vector<Bookmark>& pages, BRect field) {
    if (!Lock())
      return;
    Clear();
    float height = 0.0f;
    for (size_t i = 0; i < pages.size(); ++i) {
      SuggestionItem* item = new SuggestionItem(pages[i]);
      list_->AddItem(item);
      height += ceilf(item->Height());
    }
    SetWorkspaces(B_CURRENT_WORKSPACE);
    MoveTo(field.left, field.bottom + 2.0f);
    ResizeTo(field.Width(), height - 1.0f);
    if (IsHidden())
      Show();
    Unlock();
  }

  void HidePages() {
    if (!Lock())
      return;
    if (!IsHidden())
      Hide();
    Unlock();
  }

  void SelectPage(int index) {
    if (!Lock())
      return;
    if (index < 0)
      list_->DeselectAll();
    else
      list_->Select(index);
    Unlock();
  }

  void Destroy() {
    if (Lock()) {
      Clear();
      Quit();
    }
  }

 private:
  void Clear() {
    for (int32 i = 0; i < list_->CountItems(); ++i)
      delete list_->ItemAt(i);
    list_->MakeEmpty();
  }

  SuggestionList* list_;
};

// The field's side of it. Everything runs on the browser window's thread.
class AddressSuggestions {
 public:
  AddressSuggestions(BTextControl* address, const std::string* page_url)
      : address_(address), page_url_(page_url) {}

  ~AddressSuggestions() {
    if (window_ != NULL)
      window_->Destroy();
  }

  // The field's text changed: typed, or set by this program.
  void Edited() {
    const std::string text = address_->Text();
    if (!address_->TextView()->IsFocus() || text == placed_ ||
        text == *page_url_)
      return;
    placed_.clear();
    typed_ = text;
    selected_ = -1;
    pages_ = SuggestFromHistory(text, 8);
    if (pages_.empty()) {
      Hide();
      return;
    }
    if (window_ == NULL)
      window_ = new SuggestionWindow(BMessenger(address_->Parent()));
    visible_ = true;
    window_->ShowPages(pages_, address_->ConvertToScreen(address_->Bounds()));
  }

  // A key for the address field; true if it was used up here.
  bool KeyDown(char key) {
    if (!address_->TextView()->IsFocus())
      return false;
    if (key == B_RETURN) {
      // BTextControl sends its message when it loses the focus too, and not
      // for Return on unchanged text, so it has none and Return is taken here.
      address_->Window()->PostMessage(kMsgGo, address_->Parent());
      return true;
    }
    if (!visible_)
      return false;
    const int count = static_cast<int>(pages_.size());
    switch (key) {
      case B_DOWN_ARROW:
        Pick(selected_ + 1 < count ? selected_ + 1 : -1);
        return true;
      case B_UP_ARROW:
        Pick(selected_ >= 0 ? selected_ - 1 : count - 1);
        return true;
      case B_ESCAPE:
        Pick(-1);
        Hide();
        return true;
      case B_TAB:
        Hide();
        return false;
      default:
        return false;
    }
  }

  // Row `index` goes into the field; -1 is what was typed.
  void Pick(int index) {
    if (index >= static_cast<int>(pages_.size()))
      return;
    selected_ = index;
    placed_ = index < 0 ? typed_ : pages_[index].url;
    address_->SetText(placed_.c_str());
    const int32 end = address_->TextView()->TextLength();
    address_->TextView()->Select(end, end);
    window_->SelectPage(index);
  }

  void Hide() {
    if (!visible_)
      return;
    visible_ = false;
    window_->HidePages();
  }

 private:
  BTextControl* address_;
  const std::string* page_url_;
  SuggestionWindow* window_ = NULL;
  std::vector<Bookmark> pages_;
  std::string typed_;
  std::string placed_;
  int selected_ = -1;
  bool visible_ = false;
};

// Sees every message of the browser window first: keys for the list, and
// whatever should close it.
class SuggestionFilter : public BMessageFilter {
 public:
  explicit SuggestionFilter(AddressSuggestions* suggestions)
      : BMessageFilter(B_ANY_DELIVERY, B_ANY_SOURCE),
        suggestions_(suggestions) {}

  filter_result Filter(BMessage* message, BHandler** target) override {
    switch (message->what) {
      case B_KEY_DOWN: {
        const char* bytes = NULL;
        int32 modifiers = 0;
        message->FindInt32("modifiers", &modifiers);
        if ((modifiers & (B_COMMAND_KEY | B_CONTROL_KEY | B_OPTION_KEY)) == 0 &&
            message->FindString("bytes", &bytes) == B_OK && bytes != NULL &&
            bytes[0] != '\0' && bytes[1] == '\0' &&
            suggestions_->KeyDown(bytes[0]))
          return B_SKIP_MESSAGE;
        break;
      }
      case B_MOUSE_DOWN:
      case B_WINDOW_ACTIVATED:
      case B_WINDOW_MOVED:
      case B_WINDOW_RESIZED:
      case B_MINIMIZE:
      case B_WORKSPACE_ACTIVATED:
        suggestions_->Hide();
        break;
    }
    return B_DISPATCH_MESSAGE;
  }

 private:
  AddressSuggestions* suggestions_;
};

class BrowserChromeView : public BView {
 public:
  BrowserChromeView(BRect frame, HaikuBrowserChromeClient* client)
      : BView(frame, kChromeViewName, B_FOLLOW_LEFT_RIGHT | B_FOLLOW_TOP,
              B_WILL_DRAW | B_FRAME_EVENTS),
        client_(client) {
    SetViewUIColor(B_PANEL_BACKGROUND_COLOR);

    float x = kPadding;
    back_ = AddButton(&x, "back", ChromeButton::Glyph::kBack, kMsgBack);
    forward_ =
        AddButton(&x, "forward", ChromeButton::Glyph::kForward, kMsgForward);
    reload_ =
        AddButton(&x, "reload", ChromeButton::Glyph::kReload, kMsgReloadStop);
    reload_->SetEnabled(true);

    // Bookmark buttons sit at the right-hand end, so the address field is
    // between the navigation controls and them. Their frames are fixed up in
    // Layout() along with the field.
    // Hidden until a page says it can be installed. Created here rather than
    // on demand so Layout() never has to care whether it exists.
    install_ = new ChromeButton(BRect(0, 0, kButtonSize - 1, kButtonSize - 1),
                                "install", ChromeButton::Glyph::kInstall,
                                kMsgInstall);
    install_->SetEnabled(true);
    install_->Hide();
    AddChild(install_);

    star_ = new ChromeButton(BRect(0, 0, kButtonSize - 1, kButtonSize - 1),
                             "add bookmark", ChromeButton::Glyph::kStar,
                             kMsgAddBookmark);
    star_->SetEnabled(true);
    AddChild(star_);
    bookmarks_ = new ChromeButton(BRect(0, 0, kButtonSize - 1, kButtonSize - 1),
                                  "bookmarks", ChromeButton::Glyph::kList,
                                  kMsgOpenBookmarks);
    bookmarks_->SetEnabled(true);
    AddChild(bookmarks_);

    address_ = new BTextControl(AddressFrame(x), "address", nullptr, "",
                                NULL,
                                B_FOLLOW_LEFT_RIGHT | B_FOLLOW_TOP);
    address_->SetModificationMessage(new BMessage(kMsgAddressEdited));
    address_->SetDivider(0.0f);
    address_->TextView()->AddFilter(
        new AddressEscapeFilter(address_->TextView(), &current_url_));
    AddChild(address_);
    suggestions_.reset(new AddressSuggestions(address_, &current_url_));
    address_left_ = x;
    Layout(Bounds().Width());
  }

  void AttachedToWindow() override {
    BView::AttachedToWindow();
    address_->SetTarget(this);
    // The window owns the filter and deletes it.
    Window()->AddCommonFilter(new SuggestionFilter(suggestions_.get()));
  }

  void FrameResized(float width, float height) override {
    BView::FrameResized(width, height);
    Layout(width);
  }

  void MessageReceived(BMessage* message) override {
    switch (message->what) {
      case kMsgBack:
        client_->OnBack();
        return;
      case kMsgForward:
        client_->OnForward();
        return;
      case kMsgReloadStop:
        client_->OnReloadOrStop();
        return;
      case kMsgFocusAddress:
        // Command+L: the address, selected, ready to be typed over.
        address_->MakeFocus(true);
        address_->TextView()->SelectAll();
        return;
      case kMsgGo:
        suggestions_->Hide();
        client_->OnNavigate(address_->Text() != nullptr ? address_->Text()
                                                        : "");
        // Hand the keyboard to the page. Left in the field, the next keys
        // edit the URL, and SetAddress() keeps skipping updates because the
        // field has focus.
        if (BView* content = Window()->FindView("Chromium canvas"))
          content->MakeFocus(true);
        return;
      case kMsgAddressEdited:
        suggestions_->Edited();
        return;
      case kMsgSuggestionPicked: {
        int32 index = -1;
        if (message->FindInt32("index", &index) != B_OK || index < 0)
          return;
        suggestions_->Pick(index);
        Window()->PostMessage(kMsgGo, this);
        return;
      }
      case kMsgAddBookmark:
        // The star toggles: pressed in on a bookmarked page, and pressing
        // it again takes the bookmark away.
        if (UrlStore::Bookmarks().Contains(current_url_))
          UrlStore::Bookmarks().Remove(current_url_);
        else
          UrlStore::Bookmarks().Add(current_url_, current_title_);
        UpdateStar();
        if (bookmarks_window_ != nullptr)
          bookmarks_window_->Refresh();
        return;
      case kMsgOpenBookmarks:
        ShowMenu();
        return;
      case kMsgNewWindow:
        client_->OnNewWindow();
        return;
      case kMsgShowBookmarks:
        ShowList(&bookmarks_window_, false);
        return;
      case kMsgShowHistory:
        ShowList(&history_window_, true);
        return;
      case kMsgShowDownloads:
        ShowDownloadsWindow();
        return;
      case kMsgShowPasskeys:
        HaikuShowPasskeysWindow();
        return;
      case kMsgDefaultBrowser:
        RunDefaultBrowserScript();
        return;
      case kMsgInstall:
        client_->OnInstall();
        return;
      case kMsgExtensionAction: {
        const char* id = nullptr;
        if (message->FindString("id", &id) == B_OK && id != nullptr)
          client_->OnExtensionAction(id);
        return;
      }
      default:
        BView::MessageReceived(message);
    }
  }

  void UpdateStar() {
    star_->SetLatched(UrlStore::Bookmarks().Contains(current_url_));
  }

  void SetAddress(const char* url) {
    current_url_ = url != nullptr ? url : "";
    UpdateStar();
    // Every page the window shows goes into the history, typed or followed.
    // SetAddress() repeats for one page as it loads; only a change counts.
    if (IsHistoryURL(current_url_) &&
        !UrlStore::History().IsLatest(current_url_)) {
      UrlStore::History().Add(current_url_, std::string());
      if (history_window_ != nullptr)
        history_window_->Refresh();
    }
    // Do not fight the user: a page that finishes loading while they are
    // typing must not replace what is in the field.
    if (address_->TextView() != nullptr && address_->TextView()->IsFocus())
      return;
    address_->SetText(url);
  }

  void SetPageTitle(const char* title) {
    current_title_ = title != nullptr ? title : "";
    if (IsHistoryURL(current_url_)) {
      UrlStore::History().SetTitle(current_url_, current_title_);
      if (history_window_ != nullptr)
        history_window_->Refresh();
    }
  }

  void SetNavState(bool can_go_back, bool can_go_forward, bool is_loading) {
    back_->SetEnabled(can_go_back);
    forward_->SetEnabled(can_go_forward);
    reload_->SetGlyph(is_loading ? ChromeButton::Glyph::kStop
                                 : ChromeButton::Glyph::kReload);
  }

  // Show or hide the install button. Re-lays out, because the address field
  // has to give up or take back the width.
  void SetInstallable(bool installable, const std::string& app_name) {
    const bool showing = !install_->IsHidden();
    if (installable == showing) {
      if (installable)
        install_->SetToolTip(app_name.empty()
                                 ? "Install this app"
                                 : ("Install " + app_name).c_str());
      return;
    }
    if (installable) {
      install_->SetToolTip(app_name.empty() ? "Install this app"
                                            : ("Install " + app_name).c_str());
      install_->Show();
    } else {
      install_->Hide();
    }
    Layout(Bounds().Width());
    Invalidate();
  }

  // Adds or updates one extension's button; `visible` false removes it.
  void SetExtensionAction(const std::string& id,
                          bool visible,
                          const std::string& title,
                          const uint32_t* argb,
                          int width,
                          int height,
                          const std::string& badge,
                          uint32_t badge_argb) {
    auto it = std::find_if(actions_.begin(), actions_.end(),
                           [&id](ExtensionActionButton* button) {
                             return button->id() == id;
                           });
    if (!visible) {
      if (it == actions_.end())
        return;
      RemoveChild(*it);
      delete *it;
      actions_.erase(it);
    } else {
      ExtensionActionButton* button = nullptr;
      if (it == actions_.end()) {
        button = new ExtensionActionButton(id);
        AddChild(button);
        actions_.push_back(button);
      } else {
        button = *it;
      }
      button->Set(title, argb, width, height, badge, badge_argb);
    }
    Layout(Bounds().Width());
    Invalidate();
  }

 private:
  // The menu button: Bookmarks, History, Downloads and Passkeys, dropped
  // below it.
  void ShowMenu() {
    BPopUpMenu* menu = new BPopUpMenu("menu", false, false);
    menu->AddItem(new BMenuItem("Bookmarks" B_UTF8_ELLIPSIS,
                                new BMessage(kMsgShowBookmarks)));
    menu->AddItem(new BMenuItem("History" B_UTF8_ELLIPSIS,
                                new BMessage(kMsgShowHistory)));
    menu->AddItem(new BMenuItem("Downloads" B_UTF8_ELLIPSIS,
                                new BMessage(kMsgShowDownloads)));
    menu->AddItem(new BMenuItem(HaikuPasskeysMenuLabel(),
                                new BMessage(kMsgShowPasskeys)));
    menu->AddSeparatorItem();
    menu->AddItem(new BMenuItem("Default browser" B_UTF8_ELLIPSIS,
                                new BMessage(kMsgDefaultBrowser)));
    menu->SetTargetForItems(this);
    menu->SetAsyncAutoDestruct(true);
    const BRect frame = bookmarks_->ConvertToScreen(bookmarks_->Bounds());
    // Below the button; the menu moves itself left to stay on screen.
    menu->Go(BPoint(frame.left, frame.bottom + 1), true, true, frame, true);
  }

  void ShowList(BookmarksWindow** window, bool history) {
    if (*window == nullptr)
      *window = new BookmarksWindow(client_, history);
    else
      (*window)->Refresh();
    if ((*window)->Lock()) {
      if ((*window)->IsHidden())
        (*window)->Show();
      (*window)->Activate(true);
      (*window)->Unlock();
    }
  }

  // The address field takes whatever is left between the navigation buttons
  // and the two bookmark buttons at the right edge.
  void Layout(float width) {
    const float top = (kChromeHeight - kButtonSize) / 2.0f;
    const int right_buttons = (install_->IsHidden() ? 2 : 3) +
                              static_cast<int>(actions_.size());
    const float right_block = right_buttons * (kButtonSize + kPadding);
    bookmarks_->MoveTo(width - kButtonSize - kPadding, top);
    star_->MoveTo(width - 2 * kButtonSize - 2 * kPadding, top);
    install_->MoveTo(width - 3 * kButtonSize - 3 * kPadding, top);
    // Extension buttons, as in Chrome, between the address field and the
    // browser's own buttons.
    int slot = install_->IsHidden() ? 3 : 4;
    for (auto it = actions_.rbegin(); it != actions_.rend(); ++it, ++slot)
      (*it)->MoveTo(width - slot * (kButtonSize + kPadding), top);
    const float address_width =
        width - address_left_ - kPadding - right_block;
    // BTextControl sizes itself to its font, which can leave it shorter than
    // the buttons beside it. Give it the buttons' top and height, and centre
    // the line inside.
    address_->MoveTo(address_left_, top);
    address_->ResizeTo(address_width > 40.0f ? address_width : 40.0f,
                       kButtonSize - 1);
    CenterAddressText();
  }

  void CenterAddressText() {
    BTextView* text = address_->TextView();
    if (text == nullptr)
      return;
    // BTextControl::FrameResized() only follows a width change; the text
    // view, and the frame stroked 2 px around it, keep the old height.
    BRect frame = address_->Bounds();
    frame.InsetBy(2.0f, 2.0f);
    text->MoveTo(frame.LeftTop());
    text->ResizeTo(frame.Width(), frame.Height());
    address_->Invalidate();
    font_height fh;
    text->GetFontHeight(&fh);
    const float line = ceilf(fh.ascent + fh.descent + fh.leading);
    const float free = text->Bounds().Height() - line;
    const float inset = free > 0.0f ? floorf(free / 2.0f) : 0.0f;
    float left = 0, top = 0, right = 0, bottom = 0;
    text->GetInsets(&left, &top, &right, &bottom);
    text->SetInsets(left, inset, right, 0.0f);
    // SetInsets() only records the insets. Outside the layout system the text
    // rect moves to them in FrameResized(), which returns early for
    // BTextControl's text view because it is resizable; SetTextRect() resets
    // the rect from the insets either way.
    BRect rect = text->Bounds().OffsetToCopy(B_ORIGIN);
    rect.left += left;
    rect.top += inset;
    rect.right -= right;
    text->SetTextRect(rect);
  }

  ChromeButton* AddButton(float* x,
                          const char* name,
                          ChromeButton::Glyph glyph,
                          uint32 what) {
    const float top = (kChromeHeight - kButtonSize) / 2.0f;
    BRect frame(*x, top, *x + kButtonSize - 1, top + kButtonSize - 1);
    ChromeButton* button = new ChromeButton(frame, name, glyph, what);
    AddChild(button);
    *x += kButtonSize + kPadding;
    return button;
  }

  BRect AddressFrame(float left) const {
    BRect frame(left, kPadding, Bounds().right - kPadding,
                kChromeHeight - kPadding - 1);
    return frame;
  }

  HaikuBrowserChromeClient* client_;
  ChromeButton* back_ = nullptr;
  ChromeButton* forward_ = nullptr;
  ChromeButton* reload_ = nullptr;
  ChromeButton* install_ = nullptr;
  ChromeButton* star_ = nullptr;
  ChromeButton* bookmarks_ = nullptr;
  std::vector<ExtensionActionButton*> actions_;
  BTextControl* address_ = nullptr;
  std::unique_ptr<AddressSuggestions> suggestions_;
  float address_left_ = 0.0f;

  // What the shell last told us we are showing, which is what the star
  // bookmarks. Kept here rather than asked for on demand: the button is
  // clicked on the looper thread and the WebContents may only be touched on
  // the UI thread.
  std::string current_url_;
  std::string current_title_;

  // Created on first use and then kept: a bookmark window that is closed is
  // hidden rather than quit, so its search text and scroll position survive.
  BookmarksWindow* bookmarks_window_ = nullptr;
  BookmarksWindow* history_window_ = nullptr;
};

BrowserChromeView* ChromeOf(BWindow* window) {
  BView* view = window->FindView(kChromeViewName);
  // Named uniquely by this file and added only by AttachBrowserChrome(), so a
  // hit is always ours.
  return static_cast<BrowserChromeView*>(view);
}

}  // namespace

namespace {

// The BWindow behind `widget`, or behind the process's only window when the
// caller passes a null widget -- which content/shell does, because that is
// still all viz gives it.
BWindow* NativeWindowFor(gfx::AcceleratedWidget widget) {
  HaikuWindowManager* manager = GetProcessWindowManager();
  if (manager == nullptr)
    return nullptr;
  if (widget == gfx::kNullAcceleratedWidget)
    widget = manager->SoleWidget();
  HaikuWindow* window = manager->FindWindow(widget);
  return window == nullptr ? nullptr : window->GetNativeWindow();
}

}  // namespace

int AttachBrowserChrome(gfx::AcceleratedWidget widget,
                        HaikuBrowserChromeClient* client) {
  HaikuWindowManager* manager = GetProcessWindowManager();
  if (manager == nullptr)
    return 0;
  if (widget == gfx::kNullAcceleratedWidget)
    widget = manager->SoleWidget();
  HaikuWindow* window = manager->FindWindow(widget);
  if (window == nullptr)
    return 0;
  BWindow* native = window->GetNativeWindow();
  if (native == nullptr || !native->Lock())
    return 0;
  BRect frame = native->Bounds();
  frame.bottom = frame.top + kChromeHeight - 1;
  BrowserChromeView* chrome = new BrowserChromeView(frame, client);
  native->AddChild(chrome);
  // A new tab in other browsers; here a new window, since there are no tabs.
  // The window sees these before the page does.
  native->AddShortcut('N', B_COMMAND_KEY, new BMessage(kMsgNewWindow), chrome);
  native->AddShortcut('T', B_COMMAND_KEY, new BMessage(kMsgNewWindow), chrome);
  // As in WebPositive. In the address field BWindow gives Command+arrow to
  // the field (start and end of the line) before any shortcut.
  native->AddShortcut(B_LEFT_ARROW, B_COMMAND_KEY, new BMessage(kMsgBack),
                      chrome);
  native->AddShortcut(B_RIGHT_ARROW, B_COMMAND_KEY, new BMessage(kMsgForward),
                      chrome);
  native->AddShortcut('L', B_COMMAND_KEY, new BMessage(kMsgFocusAddress),
                      chrome);
  native->Unlock();

  // After unlocking: SetTopInset() grows the window and moves the content view
  // itself, taking the lock again as it goes.
  window->SetTopInset(static_cast<int>(kChromeHeight));
  return static_cast<int>(kChromeHeight);
}

void SetBrowserChromeAddress(gfx::AcceleratedWidget widget,
                             const std::string& url) {
  BWindow* window = NativeWindowFor(widget);
  if (window == nullptr || !window->Lock())
    return;
  BrowserChromeView* chrome = ChromeOf(window);
  if (chrome != nullptr)
    chrome->SetAddress(url.c_str());
  window->Unlock();
}

void SetBrowserChromeTitle(gfx::AcceleratedWidget widget,
                           const std::string& title) {
  BWindow* window = NativeWindowFor(widget);
  if (window == nullptr || !window->Lock())
    return;
  BrowserChromeView* chrome = ChromeOf(window);
  if (chrome != nullptr)
    chrome->SetPageTitle(title.c_str());
  window->Unlock();
}

void SetBrowserChromeNavState(gfx::AcceleratedWidget widget,
                              bool can_go_back,
                              bool can_go_forward,
                              bool is_loading) {
  BWindow* window = NativeWindowFor(widget);
  if (window == nullptr || !window->Lock())
    return;
  BrowserChromeView* chrome = ChromeOf(window);
  if (chrome != nullptr)
    chrome->SetNavState(can_go_back, can_go_forward, is_loading);
  window->Unlock();
}

void SetBrowserChromeInstallable(gfx::AcceleratedWidget widget,
                                 bool installable,
                                 const std::string& app_name) {
  BWindow* window = NativeWindowFor(widget);
  if (window == nullptr || !window->Lock())
    return;
  BrowserChromeView* chrome = ChromeOf(window);
  if (chrome != nullptr)
    chrome->SetInstallable(installable, app_name);
  window->Unlock();
}

void SetBrowserChromeExtensionAction(gfx::AcceleratedWidget widget,
                                     const std::string& extension_id,
                                     bool visible,
                                     const std::string& title,
                                     const uint32_t* argb,
                                     int width,
                                     int height,
                                     const std::string& badge,
                                     uint32_t badge_argb) {
  BWindow* window = NativeWindowFor(widget);
  if (window == nullptr || !window->Lock())
    return;
  BrowserChromeView* chrome = ChromeOf(window);
  if (chrome != nullptr) {
    chrome->SetExtensionAction(extension_id, visible, title, argb, width,
                               height, badge, badge_argb);
  }
  window->Unlock();
}

void SetNativeWindowTitle(gfx::AcceleratedWidget widget,
                          const std::string& title) {
  BWindow* window = NativeWindowFor(widget);
  if (window == nullptr || title.empty() || !window->Lock())
    return;
  window->SetTitle(title.c_str());
  window->Unlock();
}

void SetWindowActivationCallback(gfx::AcceleratedWidget widget,
                                 base::RepeatingCallback<void(bool)> callback) {
  BWindow* window = NativeWindowFor(widget);
  if (window == nullptr || !window->Lock())
    return;
  // Every browser window is a BrowserNativeWindow; this file has RTTI.
  if (auto* native = dynamic_cast<BrowserNativeWindow*>(window))
    native->SetActivationCallback(std::move(callback));
  window->Unlock();
}

void HaikuShowImageMenu(gfx::AcceleratedWidget widget,
                        const gfx::Point& where,
                        base::OnceClosure save) {
  BWindow* window = NativeWindowFor(widget);
  if (window == nullptr || !window->Lock())
    return;
  BView* canvas = window->FindView("Chromium canvas");
  auto* native = dynamic_cast<BrowserNativeWindow*>(window);
  if (canvas != nullptr && native != nullptr) {
    native->ShowImageMenu(
        canvas->ConvertToScreen(BPoint(where.x(), where.y())),
        base::SingleThreadTaskRunner::GetCurrentDefault(), std::move(save));
  }
  window->Unlock();
}

namespace {

// Box-filter one axis-aligned rectangle of the source into one destination
// pixel. Averaging rather than picking a nearest neighbour because these are
// large downscales -- a 512x512 manifest icon into 16x16 -- and a nearest
// neighbour of that ratio keeps one pixel in a thousand and looks like noise.
uint32_t AveragePixels(const uint32_t* argb,
                       int width,
                       int height,
                       int x0,
                       int y0,
                       int x1,
                       int y1) {
  if (x1 <= x0)
    x1 = x0 + 1;
  if (y1 <= y0)
    y1 = y0 + 1;
  if (x1 > width)
    x1 = width;
  if (y1 > height)
    y1 = height;

  uint32_t a_sum = 0, r_sum = 0, g_sum = 0, b_sum = 0, n = 0;
  for (int y = y0; y < y1; ++y) {
    for (int x = x0; x < x1; ++x) {
      const uint32_t p = argb[y * width + x];
      const uint32_t a = (p >> 24) & 0xff;
      // Weight colour by coverage so a transparent edge does not drag the
      // average toward whatever colour happens to sit behind it.
      a_sum += a;
      r_sum += ((p >> 16) & 0xff) * a;
      g_sum += ((p >> 8) & 0xff) * a;
      b_sum += (p & 0xff) * a;
      ++n;
    }
  }
  if (n == 0)
    return 0;
  const uint32_t a = a_sum / n;
  if (a_sum == 0)
    return 0;
  const uint32_t r = r_sum / a_sum;
  const uint32_t g = g_sum / a_sum;
  const uint32_t b = b_sum / a_sum;
  return (a << 24) | (r << 16) | (g << 8) | b;
}

// Haiku's B_RGBA32 is byte order B, G, R, A on a little-endian machine, and
// the bitmap wants premultiplied alpha.
bool FillIconBitmap(BBitmap* bitmap,
                    const uint32_t* argb,
                    int width,
                    int height,
                    int side) {
  uint8* bits = static_cast<uint8*>(bitmap->Bits());
  if (bits == nullptr)
    return false;
  const int32 row_bytes = bitmap->BytesPerRow();
  for (int y = 0; y < side; ++y) {
    uint8* row = bits + y * row_bytes;
    for (int x = 0; x < side; ++x) {
      const uint32_t p =
          AveragePixels(argb, width, height, x * width / side,
                        y * height / side, (x + 1) * width / side,
                        (y + 1) * height / side);
      const uint32_t a = (p >> 24) & 0xff;
      row[x * 4 + 0] = static_cast<uint8>(((p & 0xff) * a) / 255);
      row[x * 4 + 1] = static_cast<uint8>((((p >> 8) & 0xff) * a) / 255);
      row[x * 4 + 2] = static_cast<uint8>((((p >> 16) & 0xff) * a) / 255);
      row[x * 4 + 3] = static_cast<uint8>(a);
    }
  }
  return true;
}

}  // namespace

bool SetFileIcon(const std::string& path,
                 const uint32_t* argb,
                 int width,
                 int height) {
  if (argb == nullptr || width <= 0 || height <= 0)
    return false;

  BNode node(path.c_str());
  if (node.InitCheck() != B_OK)
    return false;
  BNodeInfo info(&node);
  if (info.InitCheck() != B_OK)
    return false;

  bool any = false;
  const struct {
    int side;
    icon_size which;
  } sizes[] = {{32, B_LARGE_ICON}, {16, B_MINI_ICON}};
  for (const auto& entry : sizes) {
    BBitmap bitmap(BRect(0, 0, entry.side - 1, entry.side - 1), B_RGBA32);
    if (bitmap.InitCheck() != B_OK)
      continue;
    if (!FillIconBitmap(&bitmap, argb, width, height, entry.side))
      continue;
    if (info.SetIcon(&bitmap, entry.which) == B_OK)
      any = true;
  }
  return any;
}

namespace {

// ---- Downloads ---------------------------------------------------------
//
// content_shell has no download UI of its own (its delegate asks for a save
// path only on Windows and cancels everywhere else). R Chromium saves every
// download to ~/Downloads and shows it here: one row per download with a
// progress bar, the bytes so far and the rate. When a download finishes the
// Downloads folder opens in Tracker.
//
// content/shell pushes state with HaikuDownloadsUpdate() from its UI thread;
// that only posts a message, and everything else runs on this window's
// thread. Cancel goes back through the callback content/shell registered,
// posted to the thread that registered it.

enum { kDlInProgress = 0, kDlComplete, kDlCancelled, kDlFailed };

// Haiku scales its UI by the default font size, 12 pt being 1x.
float DownloadsScale() {
  const float scale = be_plain_font != nullptr ? be_plain_font->Size() / 12.0f
                                               : 1.0f;
  return scale < 1.0f ? 1.0f : scale;
}

float DownloadsPadding() {
  return roundf(3.0f * DownloadsScale());
}

struct DownloadCancelTarget {
  base::Lock lock;
  scoped_refptr<base::SingleThreadTaskRunner> task_runner;
  base::RepeatingCallback<void(uint32_t)> callback;
};

DownloadCancelTarget& GetDownloadCancelTarget() {
  static base::NoDestructor<DownloadCancelTarget> target;
  return *target;
}

// On the Downloads window's thread.
void RunDownloadCancel(uint32_t id) {
  DownloadCancelTarget& target = GetDownloadCancelTarget();
  base::AutoLock guard(target.lock);
  if (target.task_runner && target.callback)
    target.task_runner->PostTask(FROM_HERE, base::BindOnce(target.callback, id));
}

const uint32 kMsgDownloadUpdate = 'rdlU';
const uint32 kMsgDownloadCancel = 'rdlC';
const uint32 kMsgDownloadShow = 'rdlS';
const uint32 kMsgDownloadClear = 'rdlX';
const uint32 kMsgDownloadSelect = 'rdlL';


std::string FormatBytes(long long bytes) {
  char buf[32];
  if (bytes < 1024)
    snprintf(buf, sizeof(buf), "%lld B", bytes);
  else if (bytes < 1024LL * 1024)
    snprintf(buf, sizeof(buf), "%.1f KB", bytes / 1024.0);
  else if (bytes < 1024LL * 1024 * 1024)
    snprintf(buf, sizeof(buf), "%.1f MB", bytes / (1024.0 * 1024));
  else
    snprintf(buf, sizeof(buf), "%.2f GB", bytes / (1024.0 * 1024 * 1024));
  return buf;
}

// Opens `path` in Tracker if it is a folder, or the folder holding it.
void ShowInTracker(const char* path) {
  if (path == nullptr || path[0] == '\0' || be_roster == nullptr)
    return;
  BEntry entry(path, true);
  if (entry.InitCheck() != B_OK)
    return;
  if (!entry.IsDirectory()) {
    BEntry parent;
    if (entry.GetParent(&parent) != B_OK)
      return;
    entry = parent;
  }
  entry_ref ref;
  if (entry.GetRef(&ref) == B_OK)
    be_roster->Launch(&ref);
}

class DownloadListItem : public BListItem {
 public:
  explicit DownloadListItem(unsigned int id) : id_(id) {}

  unsigned int id() const { return id_; }
  int state() const { return state_; }
  const std::string& path() const { return path_; }

  void Set(const char* name,
           const char* path,
           long long received,
           long long total,
           long long speed,
           int state) {
    name_ = name != nullptr ? name : "";
    path_ = path != nullptr ? path : "";
    received_ = received;
    total_ = total;
    speed_ = speed;
    state_ = state;
  }

  void Update(BView* owner, const BFont* font) override {
    BListItem::Update(owner, font);
    font_height fh;
    font->GetHeight(&fh);
    line_ = ceilf(fh.ascent + fh.descent + fh.leading);
    SetHeight(roundf(line_ * 2 + BarHeight() + DownloadsPadding() * 5));
  }

  void DrawItem(BView* owner, BRect frame, bool complete) override {
    const rgb_color bg = ui_color(IsSelected() ? B_LIST_SELECTED_BACKGROUND_COLOR
                                               : B_LIST_BACKGROUND_COLOR);
    const rgb_color fg = ui_color(IsSelected() ? B_LIST_SELECTED_ITEM_TEXT_COLOR
                                               : B_LIST_ITEM_TEXT_COLOR);
    owner->SetLowColor(bg);
    owner->FillRect(frame, B_SOLID_LOW);

    font_height fh;
    owner->GetFontHeight(&fh);
    const float pad = DownloadsPadding();
    const float left = frame.left + pad * 2;
    const float right = frame.right - pad * 2;

    // File name.
    owner->SetHighColor(fg);
    BString name(name_.c_str());
    owner->TruncateString(&name, B_TRUNCATE_MIDDLE, right - left);
    owner->DrawString(name.String(),
                      BPoint(left, frame.top + pad + fh.ascent));

    // Progress bar.
    BRect bar(left, frame.top + pad * 2 + line_, right,
              frame.top + pad * 2 + line_ + BarHeight());
    owner->SetHighColor(tint_color(bg, B_DARKEN_2_TINT));
    owner->StrokeRect(bar);
    bar.InsetBy(1, 1);
    owner->SetHighColor(tint_color(bg, B_DARKEN_1_TINT));
    owner->FillRect(bar);
    float fraction = 0.0f;
    if (state_ == kDlComplete)
      fraction = 1.0f;
    else if (total_ > 0)
      fraction = std::min(1.0f, static_cast<float>(received_) / total_);
    if (fraction > 0.0f) {
      BRect done = bar;
      done.right = bar.left + roundf((bar.Width()) * fraction);
      rgb_color fill = ui_color(B_STATUS_BAR_COLOR);
      if (state_ == kDlCancelled || state_ == kDlFailed)
        fill = tint_color(bg, B_DARKEN_3_TINT);
      owner->SetHighColor(fill);
      owner->FillRect(done);
    }

    // Status line.
    std::string status;
    switch (state_) {
      case kDlComplete:
        status = "Done - " + FormatBytes(received_);
        break;
      case kDlCancelled:
        status = "Cancelled";
        break;
      case kDlFailed:
        status = "Failed";
        break;
      default:
        status = FormatBytes(received_);
        if (total_ > 0)
          status += " of " + FormatBytes(total_);
        if (speed_ > 0) {
          status += "  (" + FormatBytes(speed_) + "/s";
          if (total_ > received_) {
            const long long secs = (total_ - received_) / speed_;
            char eta[32];
            if (secs >= 3600)
              snprintf(eta, sizeof(eta), ", %lld:%02lld:%02lld left",
                       secs / 3600, (secs / 60) % 60, secs % 60);
            else
              snprintf(eta, sizeof(eta), ", %lld:%02lld left", secs / 60,
                       secs % 60);
            status += eta;
          }
          status += ")";
        }
        break;
    }
    owner->SetHighColor(tint_color(fg, IsSelected() ? B_NO_TINT
                                                     : B_LIGHTEN_1_TINT));
    owner->DrawString(status.c_str(),
                      BPoint(left, bar.bottom + 1 + pad + fh.ascent));
  }

 private:
  static float BarHeight() { return roundf(10.0f * DownloadsScale()); }

  unsigned int id_;
  std::string name_;
  std::string path_;
  long long received_ = 0;
  long long total_ = -1;
  long long speed_ = 0;
  int state_ = kDlInProgress;
  float line_ = 14.0f;
};

class DownloadsWindow : public BWindow {
 public:
  DownloadsWindow()
      : BWindow(BRect(160, 160, 160 + 420 * DownloadsScale(), 160 + 300 * DownloadsScale()),
                "Downloads", B_TITLED_WINDOW,
                B_ASYNCHRONOUS_CONTROLS | B_AUTO_UPDATE_SIZE_LIMITS) {
    BView* back = new BView(Bounds(), "back", B_FOLLOW_ALL_SIDES, 0);
    back->SetViewUIColor(B_PANEL_BACKGROUND_COLOR);
    AddChild(back);

    const float pad = DownloadsPadding() * 2;
    BRect bounds = back->Bounds();

    cancel_ = new BButton(BRect(0, 0, 10, 10), "cancel", "Cancel",
                          new BMessage(kMsgDownloadCancel),
                          B_FOLLOW_RIGHT | B_FOLLOW_BOTTOM);
    show_ = new BButton(BRect(0, 0, 10, 10), "show", "Show in folder",
                        new BMessage(kMsgDownloadShow),
                        B_FOLLOW_RIGHT | B_FOLLOW_BOTTOM);
    clear_ = new BButton(BRect(0, 0, 10, 10), "clear", "Clear finished",
                         new BMessage(kMsgDownloadClear),
                         B_FOLLOW_LEFT | B_FOLLOW_BOTTOM);
    BButton* buttons[3] = {cancel_, show_, clear_};
    for (int i = 0; i < 3; ++i)
      buttons[i]->ResizeToPreferred();
    const float bh = cancel_->Bounds().Height();
    const float by = bounds.bottom - pad - bh;
    clear_->MoveTo(pad, by);
    cancel_->MoveTo(bounds.right - pad - cancel_->Bounds().Width(), by);
    show_->MoveTo(cancel_->Frame().left - pad - show_->Bounds().Width(), by);
    for (int i = 0; i < 3; ++i)
      back->AddChild(buttons[i]);

    BRect list_frame(pad, pad, bounds.right - pad - B_V_SCROLL_BAR_WIDTH,
                     by - pad - 2);
    list_ = new BListView(list_frame, "downloads", B_SINGLE_SELECTION_LIST,
                          B_FOLLOW_ALL_SIDES);
    list_->SetSelectionMessage(new BMessage(kMsgDownloadSelect));
    list_->SetInvocationMessage(new BMessage(kMsgDownloadShow));
    back->AddChild(new BScrollView("scroller", list_, B_FOLLOW_ALL_SIDES, 0,
                                   false, true));
    SetSizeLimits(show_->Bounds().Width() + cancel_->Bounds().Width() +
                      clear_->Bounds().Width() + pad * 5,
                  100000, bh * 4, 100000);
    UpdateButtons();
  }

  bool QuitRequested() override {
    Hide();
    return false;
  }

  void MessageReceived(BMessage* message) override {
    switch (message->what) {
      case kMsgDownloadUpdate:
        HandleUpdate(message);
        return;
      case kMsgDownloadSelect:
        UpdateButtons();
        return;
      case kMsgDownloadCancel:
        if (DownloadListItem* item = Selected()) {
          if (item->state() == kDlInProgress)
            RunDownloadCancel(item->id());
        }
        return;
      case kMsgDownloadShow:
        if (DownloadListItem* item = Selected())
          ShowInTracker(item->path().c_str());
        return;
      case kMsgDownloadClear:
        for (int32 i = list_->CountItems() - 1; i >= 0; --i) {
          DownloadListItem* item =
              static_cast<DownloadListItem*>(list_->ItemAt(i));
          if (item->state() != kDlInProgress)
            delete list_->RemoveItem(i);
        }
        UpdateButtons();
        return;
      default:
        BWindow::MessageReceived(message);
    }
  }

 private:
  DownloadListItem* Selected() {
    const int32 index = list_->CurrentSelection();
    return index < 0 ? nullptr
                     : static_cast<DownloadListItem*>(list_->ItemAt(index));
  }

  void UpdateButtons() {
    DownloadListItem* item = Selected();
    cancel_->SetEnabled(item != nullptr &&
                        item->state() == kDlInProgress);
    show_->SetEnabled(item != nullptr && !item->path().empty());
  }

  void HandleUpdate(BMessage* message) {
    const unsigned int id = message->GetUInt32("id", 0);
    const int state = message->GetInt32("state", kDlInProgress);

    DownloadListItem* item = nullptr;
    int32 index = -1;
    for (int32 i = 0; i < list_->CountItems(); ++i) {
      DownloadListItem* candidate =
          static_cast<DownloadListItem*>(list_->ItemAt(i));
      if (candidate->id() == id) {
        item = candidate;
        index = i;
        break;
      }
    }
    const bool is_new = item == nullptr;
    if (is_new) {
      // A download the user already cleared does not come back.
      if (state != kDlInProgress)
        return;
      item = new DownloadListItem(id);
    }
    const int old_state = item->state();
    item->Set(message->GetString("name", ""), message->GetString("path", ""),
              message->GetInt64("received", 0), message->GetInt64("total", -1),
              message->GetInt64("speed", 0), state);
    if (is_new) {
      list_->AddItem(item, 0);
      list_->Select(0);
      if (IsHidden())
        Show();
      else
        Activate();
    } else {
      list_->InvalidateItem(index);
    }

    if (old_state == kDlInProgress &&
        state == kDlComplete) {
      // Give the file a MIME type now, so Tracker shows its icon and knows
      // what to open it with.
      update_mime_info(item->path().c_str(), false, true, false);
      ShowInTracker(item->path().c_str());
    }
    UpdateButtons();
  }

  BListView* list_ = nullptr;
  BButton* cancel_ = nullptr;
  BButton* show_ = nullptr;
  BButton* clear_ = nullptr;
};

BLocker g_downloads_lock("rchromium downloads");
DownloadsWindow* g_downloads_window = nullptr;

// From the toolbar menu: the downloads window, empty if nothing has been
// downloaded yet.
void ShowDownloadsWindow() {
  BAutolock guard(g_downloads_lock);
  if (g_downloads_window == nullptr) {
    g_downloads_window = new DownloadsWindow();
    g_downloads_window->Show();
    return;
  }
  if (g_downloads_window->Lock()) {
    if (g_downloads_window->IsHidden())
      g_downloads_window->Show();
    g_downloads_window->Activate(true);
    g_downloads_window->Unlock();
  }
}

}  // namespace

void HaikuDownloadsSetCancelCallback(
    base::RepeatingCallback<void(uint32_t)> callback) {
  DownloadCancelTarget& target = GetDownloadCancelTarget();
  base::AutoLock guard(target.lock);
  target.task_runner = base::SingleThreadTaskRunner::GetCurrentDefault();
  target.callback = std::move(callback);
}

void HaikuDownloadsUpdate(uint32_t id,
                          const std::string& file_name,
                          const std::string& full_path,
                          int64_t received,
                          int64_t total,
                          int64_t bytes_per_second,
                          HaikuDownloadState state) {
  if (be_app == nullptr)
    return;
  int dl_state = kDlInProgress;
  switch (state) {
    case HaikuDownloadState::kInProgress:
      break;
    case HaikuDownloadState::kComplete:
      dl_state = kDlComplete;
      break;
    case HaikuDownloadState::kCancelled:
      dl_state = kDlCancelled;
      break;
    case HaikuDownloadState::kFailed:
      dl_state = kDlFailed;
      break;
  }
  {
    BAutolock guard(g_downloads_lock);
    if (g_downloads_window == nullptr) {
      g_downloads_window = new DownloadsWindow();
      // Run the looper hidden; the first download shows it.
      g_downloads_window->Hide();
      g_downloads_window->Show();
    }
  }
  BMessage message(kMsgDownloadUpdate);
  message.AddUInt32("id", id);
  message.AddString("name", file_name.c_str());
  message.AddString("path", full_path.c_str());
  message.AddInt64("received", received);
  message.AddInt64("total", total);
  message.AddInt64("speed", bytes_per_second);
  message.AddInt32("state", dl_state);
  g_downloads_window->PostMessage(&message);
}

namespace {

// Links and files from other applications. With R Chromium as the default
// browser (packaging/default-browser.sh), Haiku starts the launcher with the
// link; when the browser already runs, the launcher hands the link to it as a
// B_ARGV_RECEIVED message (`hey <team> _ARG ...`) and ends. Tracker's "Open
// with" and drops on the icon arrive as B_REFS_RECEIVED. Each opens in a new
// window, on the UI thread, through SetOpenURLCallback(); until that is set
// they wait here.
struct OpenURLTarget {
  base::Lock lock;
  scoped_refptr<base::SingleThreadTaskRunner> task_runner;
  base::RepeatingCallback<void(const std::string&)> callback;
  std::vector<std::string> pending;
};

OpenURLTarget& GetOpenURLTarget() {
  static base::NoDestructor<OpenURLTarget> target;
  return *target;
}

void OpenFromOtherApp(const std::string& text) {
  OpenURLTarget& target = GetOpenURLTarget();
  base::AutoLock guard(target.lock);
  if (!target.task_runner || !target.callback) {
    target.pending.push_back(text);
    return;
  }
  target.task_runner->PostTask(FROM_HERE,
                               base::BindOnce(target.callback, text));
}

// The addresses and files of a command line: every argument after the first
// that is not a switch.
std::vector<std::string> NonSwitchArgs(int32 argc, const char* const* argv) {
  std::vector<std::string> args;
  for (int32 i = 1; i < argc; i++) {
    if (argv[i] != nullptr && argv[i][0] != '\0' && argv[i][0] != '-')
      args.push_back(argv[i]);
  }
  return args;
}

void ReplyOpened(BMessage* message) {
  // The launcher waits for this answer: without it (an older browser, which
  // ignores the message) it starts a browser of its own instead.
  if (message == nullptr || !message->IsSourceWaiting())
    return;
  BMessage reply(B_REPLY);
  reply.AddBool("rchromium:opened", true);
  message->SendReply(&reply);
}

class BrowserApplication : public BApplication {
 public:
  explicit BrowserApplication(const char* signature)
      : BApplication(signature) {}

  void ArgvReceived(int32 argc, char** argv) override {
    BMessage* message = CurrentMessage();
    // BApplication posts the browser's own command line to itself at start;
    // the browser opens that by itself.
    if (message == nullptr || !message->IsSourceRemote())
      return;
    const char* cwd = nullptr;
    if (message->FindString("cwd", &cwd) != B_OK)
      cwd = nullptr;
    std::vector<std::string> items = NonSwitchArgs(argc, argv);
    // The roster can also send a browser it has just started (through the
    // launcher, which becomes the browser) the arguments it was started
    // with. Those are on the command line already: open them once.
    if (!startup_args_checked_) {
      startup_args_checked_ = true;
      if (!items.empty() &&
          items == NonSwitchArgs(__libc_argc, __libc_argv)) {
        ReplyOpened(message);
        return;
      }
    }
    for (std::string item : items) {
      // A relative file name, from a shell somewhere else.
      if (item[0] != '/' && item.find(':') == std::string::npos &&
          cwd != nullptr) {
        BPath path(cwd, item.c_str());
        if (path.InitCheck() == B_OK && BEntry(path.Path()).Exists())
          item = path.Path();
      }
      OpenFromOtherApp(item);
    }
    ReplyOpened(message);
  }

  void RefsReceived(BMessage* message) override {
    entry_ref ref;
    for (int32 i = 0; message->FindRef("refs", i, &ref) == B_OK; i++) {
      BPath path(&ref);
      if (path.InitCheck() == B_OK)
        OpenFromOtherApp(path.Path());
    }
    ReplyOpened(message);
  }

 private:
  bool startup_args_checked_ = false;
};

int32 WaitForTeam(void* data) {
  status_t result;
  wait_for_thread(static_cast<thread_id>(reinterpret_cast<addr_t>(data)),
                  &result);
  return 0;
}

}  // namespace

BApplication* CreateHaikuApplication(const char* signature) {
  return new BrowserApplication(signature);
}

void SetOpenURLCallback(
    base::RepeatingCallback<void(const std::string&)> callback) {
  OpenURLTarget& target = GetOpenURLTarget();
  std::vector<std::string> pending;
  {
    base::AutoLock guard(target.lock);
    target.task_runner = base::SingleThreadTaskRunner::GetCurrentDefault();
    target.callback = std::move(callback);
    pending.swap(target.pending);
  }
  for (const std::string& text : pending)
    OpenFromOtherApp(text);
}

namespace {

// "Default browser..." in the menu: default-browser.sh, next to the launcher
// in apps/RChromium, shows what R Chromium is and offers to make it the
// default web browser or to stop.
void RunDefaultBrowserScript() {
  BPath script;
  image_info info;
  int32 cookie = 0;
  while (get_next_image_info(B_CURRENT_TEAM, &cookie, &info) == B_OK) {
    if (info.type != B_APP_IMAGE)
      continue;
    BPath dir;
    if (BPath(info.name).GetParent(&dir) != B_OK)
      break;
    static const char* const kPlaces[] = {"default-browser.sh",
                                          "../default-browser.sh"};
    for (const char* place : kPlaces) {
      BPath candidate(dir.Path(), place, true);
      if (candidate.InitCheck() == B_OK &&
          BEntry(candidate.Path()).Exists()) {
        script = candidate;
        break;
      }
    }
    break;
  }
  if (script.InitCheck() != B_OK) {
    BAlert* alert = new BAlert("Default browser",
                               "default-browser.sh is missing from R "
                               "Chromium's folder: reinstall the package.",
                               "OK", nullptr, nullptr, B_WIDTH_AS_USUAL,
                               B_STOP_ALERT);
    alert->Go(nullptr);
    return;
  }
  const char* args[] = {"/bin/sh", script.Path(), "ask", nullptr};
  thread_id team = load_image(3, args, const_cast<const char**>(environ));
  if (team < B_OK)
    return;
  resume_thread(team);
  // Collect its exit status, so it does not linger as a dead child.
  thread_id waiter = spawn_thread(
      WaitForTeam, "default browser", B_LOW_PRIORITY,
      reinterpret_cast<void*>(static_cast<addr_t>(team)));
  if (waiter >= B_OK)
    resume_thread(waiter);
}

}  // namespace

}  // namespace ui
