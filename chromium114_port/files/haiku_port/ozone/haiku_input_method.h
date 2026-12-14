#ifndef RCHROMIUM_HAIKU_INPUT_METHOD_H_
#define RCHROMIUM_HAIKU_INPUT_METHOD_H_

#include <Messenger.h>

#include "haiku_ime_event.h"
#include "base/time/time.h"
#include "ui/base/ime/input_method_base.h"
#include "ui/gfx/geometry/rect.h"
#include "ui/gfx/native_widget_types.h"

namespace ui {

// Turns Haiku input method events into a composition on the focused text
// input client, so that pages get compositionstart/update/end and keydown
// with key "Process" (keyCode 229) and isComposing -- the way they do on
// other systems. Keys the input method lets through are handled as
// InputMethodMinimal handles them.
class InputMethodHaiku : public InputMethodBase {
 public:
  InputMethodHaiku(ImeKeyEventDispatcher* ime_key_event_dispatcher,
                   gfx::AcceleratedWidget widget);
  InputMethodHaiku(const InputMethodHaiku&) = delete;
  InputMethodHaiku& operator=(const InputMethodHaiku&) = delete;
  ~InputMethodHaiku() override;

  // The input method of `widget`'s window, or null. UI thread only.
  static InputMethodHaiku* ForWidget(gfx::AcceleratedWidget widget);

  void OnHaikuImeEvent(const HaikuImeEvent& event);

  // InputMethod:
  ui::EventDispatchDetails DispatchKeyEvent(ui::KeyEvent* event) override;
  void OnCaretBoundsChanged(const TextInputClient* client) override;
  void CancelComposition(const TextInputClient* client) override;
  bool IsCandidatePopupOpen() const override;

 protected:
  // InputMethodBase:
  void OnWillChangeFocusedClient(TextInputClient* focused_before,
                                 TextInputClient* focused) override;

 private:
  void DispatchProcessKey();
  // Asks the Haiku input method to drop its composition: the text stays
  // where Chromium put it, and the method starts afresh.
  void StopHaikuComposition();
  // Answers the method's B_INPUT_METHOD_LOCATION_REQUEST, as BTextView does,
  // with ime_rect_: where the composition starts, so a candidate window
  // (koreanime's Hanja list) opens under the text.
  void ReplyLocation();

  gfx::AcceleratedWidget widget_;
  bool composing_ = false;
  BMessenger reply_to_;
  // In the content view's coordinates (what Chromium calls screen
  // coordinates here), in pixels, from OnCaretBoundsChanged().
  gfx::Rect ime_rect_;
  // The content view's top left on the screen, from the last request.
  float view_origin_x_ = 0;
  float view_origin_y_ = 0;
  bool ime_rect_valid_ = false;
  // Until when a new ime_rect_ is sent as a further answer; see
  // OnHaikuImeEvent().
  base::TimeTicks location_wanted_until_;
};

}  // namespace ui

#endif  // RCHROMIUM_HAIKU_INPUT_METHOD_H_
