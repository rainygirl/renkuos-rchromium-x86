#ifndef RCHROMIUM_HAIKU_BROWSER_CHROME_H_
#define RCHROMIUM_HAIKU_BROWSER_CHROME_H_

#include <stdint.h>

#include <string>

#include "base/functional/callback.h"
#include "ui/gfx/geometry/point.h"
#include "ui/gfx/native_widget_types.h"

namespace ui {

// What the native toolbar needs from whoever owns the web contents.
//
// Implemented in content/shell, which cannot define the toolbar itself: every
// BView subclass must be compiled with RTTI (see haiku_beapi_looper.h), and
// content/shell is an ordinary -fno-rtti target. So the views live in
// haiku_beapi_views.cc and talk back through this plain interface, which has
// no BeAPI base and is safe to implement anywhere.
//
// Every method is called on the BWindow's looper thread. Implementations must
// hop to the UI thread themselves before touching a WebContents.
class HaikuBrowserChromeClient {
 public:
  virtual void OnBack() = 0;
  virtual void OnForward() = 0;
  // Reloads, or stops if a load is in progress -- the toolbar has one button
  // for both and tells them apart by the state it was last given.
  virtual void OnReloadOrStop() = 0;
  virtual void OnNavigate(const std::string& text) = 0;
  // The install button. Only ever reachable while the button is showing,
  // which SetBrowserChromeInstallable() decides.
  virtual void OnInstall() = 0;
  // An extension's toolbar button.
  virtual void OnExtensionAction(const std::string& extension_id) {}
  // Command+N or Command+T: open a new browser window.
  virtual void OnNewWindow() {}

 protected:
  ~HaikuBrowserChromeClient() = default;
};

// Everything below is addressed by widget rather than by BWindow so that
// content/shell never names a BeAPI type. Pass kNullAcceleratedWidget to mean
// "the only window in this process", which is what viz still hands out (see
// HaikuWindowManager::SoleWidget).

// Builds the toolbar, adds it to the window behind `widget`, and reserves room
// for it so the web content starts below. Returns its height in pixels, or 0
// if there is no such window. Call on the UI thread.
int AttachBrowserChrome(gfx::AcceleratedWidget widget,
                        HaikuBrowserChromeClient* client);

// Both take the window lock themselves, so either thread may call them, and
// both do nothing if the window has no toolbar.
void SetBrowserChromeAddress(gfx::AcceleratedWidget widget,
                             const std::string& url);
// The page title, which is what the star button files a bookmark under.
void SetBrowserChromeTitle(gfx::AcceleratedWidget widget,
                           const std::string& title);
void SetBrowserChromeNavState(gfx::AcceleratedWidget widget,
                              bool can_go_back,
                              bool can_go_forward,
                              bool is_loading);

// Show or hide the install button, and give it the app name for its tooltip.
// A page is installable when it carries a web app manifest this port can turn
// into a Deskbar entry; content/shell decides, because the manifest lives
// behind WebContents and the toolbar must not name a content type.
void SetBrowserChromeInstallable(gfx::AcceleratedWidget widget,
                                 bool installable,
                                 const std::string& app_name);

// One extension's toolbar button: its title (the tooltip), its icon as
// SetFileIcon() takes one, and its badge. `visible` false removes it.
void SetBrowserChromeExtensionAction(gfx::AcceleratedWidget widget,
                                     const std::string& extension_id,
                                     bool visible,
                                     const std::string& title,
                                     const uint32_t* argb,
                                     int width,
                                     int height,
                                     const std::string& badge,
                                     uint32_t badge_argb);

// The BWindow's own title, which is what Deskbar and the window tab show.
//
// Separate from SetBrowserChromeTitle(), which only updates the toolbar's
// idea of the page for the bookmark button. With the toolbar off -- an
// installed web app -- nothing was setting this at all and every window kept
// the name it was created with.
void SetNativeWindowTitle(gfx::AcceleratedWidget widget,
                          const std::string& title);

// Run `callback` with true when the window behind `widget` becomes the active
// window and with false when it stops being it; a null callback stops that.
// It runs on the BWindow's looper thread, so it must hop to the UI thread
// itself. Aura does not track activation for content_shell here, and a Haiku
// window behind others stays VISIBLE to it, so this is the only way the shell
// learns which window was used last (it unloads the one unused for longest
// when memory runs out, and loads it again when it comes to the front).
// Works with or without a toolbar. Call on the UI thread.
void SetWindowActivationCallback(gfx::AcceleratedWidget widget,
                                 base::RepeatingCallback<void(bool)> callback);

// Opens the menu for a right-clicked image at `where`, in the page's
// coordinates; `save` runs on the calling thread if "Save image" is chosen.
// Call on the UI thread.
void HaikuShowImageMenu(gfx::AcceleratedWidget widget,
                        const gfx::Point& where,
                        base::OnceClosure save);

// Give a file the icon attributes Tracker and Deskbar read, so an installed
// web app's launcher carries the site's own icon.
//
// `argb` is `width * height` pixels, one uint32 each, non-premultiplied
// 0xAARRGGBB -- SkColor's layout, so the caller can produce it with
// SkBitmap::getColor() and never name a Skia type here or a BeAPI one there.
// Scaled to Haiku's 32x32 and 16x16 icon sizes by this function.
bool SetFileIcon(const std::string& path,
                 const uint32_t* argb,
                 int width,
                 int height);

// The native Downloads window: a row per download with its progress,
// Cancel, "Show in folder" and "Clear finished". It opens on the first update
// for a new download; when one completes the file gets a MIME type and its
// folder opens in Tracker. Update from the UI thread; `total` is -1 when the
// size is not known. The cancel callback runs on the thread that set it.
enum class HaikuDownloadState { kInProgress, kComplete, kCancelled, kFailed };
void HaikuDownloadsUpdate(uint32_t id,
                          const std::string& file_name,
                          const std::string& full_path,
                          int64_t received,
                          int64_t total,
                          int64_t bytes_per_second,
                          HaikuDownloadState state);
void HaikuDownloadsSetCancelCallback(
    base::RepeatingCallback<void(uint32_t)> callback);

// Links and files other applications hand the browser: B_ARGV_RECEIVED (the
// launcher sends one to a running R Chromium when it is the default browser,
// see packaging/rchromium.sh) and B_REFS_RECEIVED (Tracker). `callback` runs
// on the thread that set it with each address or absolute file path; those
// that came before it was set go to it as it is set.
void SetOpenURLCallback(
    base::RepeatingCallback<void(const std::string&)> callback);

}  // namespace ui

#endif
