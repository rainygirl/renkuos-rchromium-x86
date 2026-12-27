// Copyright 2020 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "content/shell/browser/shell_platform_delegate.h"

#include <map>

#include "base/no_destructor.h"
#include "content/shell/browser/haiku_toolbar.h"
#include "content/shell/browser/haiku_passkeys.h"

#include "base/containers/contains.h"
#include "build/build_config.h"
#include "content/public/browser/render_widget_host_view.h"
#include "content/public/browser/web_contents.h"
#include "content/shell/browser/shell.h"
#include "content/shell/browser/shell_platform_data_aura.h"
#if BUILDFLAG(IS_HAIKU)
#include "content/shell/browser/shell_address_input.h"
#include "content/shell/browser/shell_browser_context.h"
#include "content/shell/browser/shell_content_browser_client.h"
#include "net/base/filename_util.h"
#endif
#include "ui/aura/env.h"
#include "ui/aura/window.h"
#include "ui/aura/layout_manager.h"
#include "ui/aura/window_event_dispatcher.h"

#if BUILDFLAG(IS_HAIKU)
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

#include <string>
#include <utility>
#include <vector>

#include "base/command_line.h"
#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/functional/bind.h"
#include "base/location.h"
#include "base/logging.h"
#include "base/memory/memory_pressure_listener.h"
#include "base/path_service.h"
#include "base/process/launch.h"
#include "base/process/process.h"
#include "base/task/thread_pool.h"
#include "content/public/browser/navigation_controller.h"
#include "content/public/browser/navigation_entry.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_split.h"
#include "base/strings/string_util.h"
#include "base/strings/utf_string_conversions.h"
#include "base/task/single_thread_task_runner.h"
#include "base/time/time.h"
// Layer violation, and a deliberate one. content/shell's DEPS allows
// +content/public only, because the shell is meant to be the canonical
// embedder. 87 did not need the exception: WebContents::GetManifest() was
// public then. It was removed, and the only way to the parsed manifest now is
// ManifestManagerHost, which lives in content/browser. An embedder outside
// the content tree could not do this; content_shell is inside it and already
// links the browser library, so the cost is the rule and not the build.
#include "content/browser/manifest/manifest_manager_host.h"
#include "content/public/browser/page.h"
#include "haiku_port/ozone/haiku_browser_chrome.h"
#include "third_party/blink/public/common/manifest/manifest_util.h"
#include "third_party/blink/public/mojom/manifest/display_mode.mojom.h"
#include "third_party/blink/public/mojom/manifest/manifest.mojom.h"
#include "third_party/skia/include/core/SkBitmap.h"
#include "ui/aura/window_tree_host.h"
#include "ui/aura/window_tree_host_observer.h"
#include "ui/gfx/geometry/size.h"
#include "url/gurl.h"
#endif

namespace content {

#if BUILDFLAG(IS_HAIKU)

// Extensions (haiku_extensions.h) open popups and are told about clicks
// through here; haiku_toolbar.h is what they see of the toolbar.
namespace haiku_extensions {
void OnActionClicked(WebContents* web_contents, const std::string& id);
}

namespace {

// Each tab's toolbar window, for GetHaikuToolbarWidget().
std::map<WebContents*, gfx::AcceleratedWidget>& ToolbarWidgets() {
  static base::NoDestructor<std::map<WebContents*, gfx::AcceleratedWidget>>
      widgets;
  return *widgets;
}
bool g_next_window_without_toolbar = false;

// Defined below, next to the rest of the install code. Declared here because
// the toolbar client is written before it and calls into it.
void OnManifestForInstall(WebContents* web_contents,
                          const blink::mojom::Manifest& manifest);

// Drives the native Haiku toolbar. Its methods run on the BWindow's looper
// thread, so each one hops to the UI thread before touching the Shell.
//
// Deliberately never destroyed. The BView that holds this pointer lives as
// long as the BWindow, which ozone tears down on its own schedule, and a
// dangling client would be a use-after-free on the looper thread -- the one
// thread whose crashes are hardest to attribute here. `shell_` is cleared in
// CleanUp() instead, so what leaks is one small object per window in a
// process that has one window.
class HaikuChromeClient : public ui::HaikuBrowserChromeClient {
 public:
  explicit HaikuChromeClient(Shell* shell)
      : shell_(shell),
        ui_task_runner_(base::SingleThreadTaskRunner::GetCurrentDefault()) {}

  // Called on the UI thread when the Shell goes away.
  void Detach() { shell_ = nullptr; }

  // RCH_INSTALL_AFTER=<seconds> presses the install button on a timer.
  //
  // The machine this port is developed on is a physical laptop reached over
  // ssh: there is no way to click anything from here, and a feature that can
  // only be tested by a person standing at it will not be tested. This runs
  // the same path the button does -- OnInstall() on the looper thread is the
  // only step it skips, and that step is a PostTask.
  void ScheduleTestInstall() {
    const char* spec = getenv("RCH_INSTALL_AFTER");
    if (spec == nullptr)
      return;
    int seconds = 0;
    if (!base::StringToInt(spec, &seconds))
      return;
    fprintf(stderr, "[RCH] scheduling install at t+%ds\n", seconds);
    fflush(stderr);
    ui_task_runner_->PostDelayedTask(
        FROM_HERE,
        base::BindOnce(&HaikuChromeClient::RunInstall,
                       base::Unretained(this)),
        base::Seconds(seconds));
  }

  // Which of Reload and Stop the one button means right now. Written on the
  // UI thread from SetIsLoading(), read on the looper thread; a stale read
  // costs at most one reload of a page that was still loading.
  void SetLoading(bool loading) { loading_ = loading; }

  void OnBack() override { Post(Action::kBack); }
  void OnForward() override { Post(Action::kForward); }
  void OnReloadOrStop() override {
    Post(loading_ ? Action::kStop : Action::kReload);
  }

  void OnNavigate(const std::string& text) override {
    const GURL url = AddressInputToURL(text);
    if (!url.is_valid())
      return;
    ui_task_runner_->PostTask(
        FROM_HERE, base::BindOnce(&HaikuChromeClient::RunNavigate,
                                  base::Unretained(this), url));
  }

  void OnInstall() override {
    ui_task_runner_->PostTask(
        FROM_HERE,
        base::BindOnce(&HaikuChromeClient::RunInstall,
                       base::Unretained(this)));
  }

  void OnExtensionAction(const std::string& extension_id) override {
    ui_task_runner_->PostTask(
        FROM_HERE, base::BindOnce(&HaikuChromeClient::RunExtensionAction,
                                  base::Unretained(this), extension_id));
  }

  void OnNewWindow() override {
    ui_task_runner_->PostTask(
        FROM_HERE, base::BindOnce(&HaikuChromeClient::RunNewWindow,
                                  base::Unretained(this)));
  }

 private:
  // On the UI thread: ask for the manifest again and install what comes back.
  void RunInstall() {
    if (shell_ == nullptr || shell_->web_contents() == nullptr)
      return;
    WebContents* contents = shell_->web_contents();
    ManifestManagerHost::GetOrCreateForPage(contents->GetPrimaryPage())
        ->GetManifest(base::BindOnce(
            [](WebContents* contents, const GURL&,
               blink::mojom::ManifestPtr manifest) {
              if (manifest)
                OnManifestForInstall(contents, *manifest);
            },
            contents));
  }

  enum class Action { kBack, kForward, kReload, kStop };

  ~HaikuChromeClient() = default;

  // "google.com" is what a person types into an address bar, and GURL on its
  // own rejects it for having no scheme. Default the scheme to https:// --
  // that is what every modern browser assumes, and defaulting to http:// only
  // forced an extra http->https redirect round trip on sites (naver, google)
  // that immediately upgrade, which on this 2-core machine is a visible delay.
  void Post(Action action) {
    ui_task_runner_->PostTask(
        FROM_HERE, base::BindOnce(&HaikuChromeClient::RunAction,
                                  base::Unretained(this), action));
  }

  void RunAction(Action action) {
    if (shell_ == nullptr)
      return;
    switch (action) {
      case Action::kBack:
        shell_->GoBackOrForward(-1);
        return;
      case Action::kForward:
        shell_->GoBackOrForward(1);
        return;
      case Action::kReload:
        shell_->Reload();
        return;
      case Action::kStop:
        shell_->Stop();
        return;
    }
  }

  void RunExtensionAction(const std::string& extension_id) {
    if (shell_ != nullptr && shell_->web_contents() != nullptr)
      haiku_extensions::OnActionClicked(shell_->web_contents(), extension_id);
  }

  void RunNavigate(const GURL& url) {
    if (shell_ != nullptr)
      shell_->LoadURL(url);
  }

  // A new window on content_shell's start page, in the same profile, so it
  // shares cookies and sign-ins with this one.
  void RunNewWindow() {
    if (shell_ == nullptr || shell_->web_contents() == nullptr)
      return;
    Shell::CreateNewWindow(shell_->web_contents()->GetBrowserContext(),
                           GURL("https://www.google.com/"), nullptr,
                           gfx::Size());
  }

  raw_ptr<Shell> shell_;
  bool loading_ = false;
  scoped_refptr<base::SingleThreadTaskRunner> ui_task_runner_;
};

// Closes the Shell when its BWindow's close button is pressed.
//
// The path is BrowserNativeWindow::QuitRequested() -> HaikuContentView ->
// HaikuWindow::OnCloseFromLooper() -> PlatformWindowDelegate::OnCloseRequest()
// -> WindowTreeHost::OnHostCloseRequested() -> here. Before this existed the
// BWindow simply hid itself and the Shell lived on, invisible, until the
// process was killed; with one window per Shell that would also leak a whole
// WebContents per closed window.
class ShellHostCloseObserver : public aura::WindowTreeHostObserver {
 public:
  ShellHostCloseObserver(Shell* shell, aura::WindowTreeHost* host)
      : shell_(shell), host_(host) {
    host_->AddObserver(this);
  }
  ~ShellHostCloseObserver() override { host_->RemoveObserver(this); }

  ShellHostCloseObserver(const ShellHostCloseObserver&) = delete;
  ShellHostCloseObserver& operator=(const ShellHostCloseObserver&) = delete;

  void OnHostCloseRequested(aura::WindowTreeHost* host) override {
    // Not synchronously: Shell::Close() deletes the Shell, and with it this
    // observer and the host that is iterating its observer list right now.
    base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE,
        base::BindOnce(&ShellHostCloseObserver::CloseShell, shell_));
  }

 private:
  static void CloseShell(Shell* shell) {
    // The Shell may already be gone (a second click on the close button
    // before the first task ran), so check it is still registered.
    if (base::Contains(Shell::windows(), shell))
      shell->Close();
  }

  raw_ptr<Shell> shell_;
  raw_ptr<aura::WindowTreeHost> host_;
};

// Upstream (shell_platform_delegate_views.cc) relies on the Views toolkit's
// own layout to keep a Shell's WebContents filling its window. This file --
// the aura path Haiku has to use instead, since there is no Views backend
// here -- never needed that: upstream only exercises it for
// --run-web-tests, where a window is sized once at creation and never
// touched again (Shell::SetContentsBounds() only forwards to
// ResizeWebContent() under IsRunWebTestsSwitchPresent()). A real,
// interactively resized window therefore had nothing keeping the
// WebContents' aura::Window in sync with its parent's bounds: it kept
// whatever size SetContents() gave it once, forever, no matter how the
// BWindow -- and the parent aura window wrapping it -- was dragged
// afterwards. The browser-side canvas and BView still resized correctly
// (HaikuWindow/HaikuContentView own that, independently of this), so the
// symptom was a window that grew or shrank while the page inside it did
// neither: a blank margin on grow, clipped content on shrink.
class ShellContentFillLayoutManager : public aura::LayoutManager {
 public:
  explicit ShellContentFillLayoutManager(aura::Window* container)
      : container_(container) {}
  ~ShellContentFillLayoutManager() override = default;

  ShellContentFillLayoutManager(const ShellContentFillLayoutManager&) = delete;
  ShellContentFillLayoutManager& operator=(
      const ShellContentFillLayoutManager&) = delete;

  void OnWindowResized() override { Relayout(); }
  void OnWindowAddedToLayout(aura::Window* child) override { Relayout(); }
  void OnWillRemoveWindowFromLayout(aura::Window* child) override {}
  void OnWindowRemovedFromLayout(aura::Window* child) override {}
  void OnChildWindowVisibilityChanged(aura::Window* child,
                                      bool visible) override {}
  void SetChildBounds(aura::Window* child,
                      const gfx::Rect& requested_bounds) override {
    // ResizeWebContent()'s web-test-only path asks for an explicit size;
    // honouring it is harmless (Relayout() below keeps it correct on every
    // real resize regardless, which is the case upstream never had to
    // handle in this file).
    SetChildBoundsDirect(child, requested_bounds);
  }

 private:
  void Relayout() {
    const gfx::Rect fill(container_->bounds().size());
    for (aura::Window* child : container_->children())
      SetChildBoundsDirect(child, fill);
  }

  raw_ptr<aura::Window> container_;
};

// ----------------------------------------------------------------- discard
//
// Chrome unloads tabs nobody has looked at for a while when memory runs
// short; its tab manager is not in content_shell. This is the shell's own,
// the same as the Chromium 154 port's with the same switches: one window is
// one page here, so on CRITICAL memory pressure (from the Haiku
// SystemMemoryPressureEvaluator, port-memory-pressure.py) it unloads the
// window that has not been active for the longest, keeping the window and
// its history, and loads it again when the window is activated. Never the
// active window, nor one that plays sound, is being captured, is still
// loading or is not an http(s) page, nor one active within the last
// --rch-discard=<minutes> (default 5; "off" turns discarding off). At most
// one window per kMinInterval, so the memory one discard frees is counted
// before the next.
//
// 114 has no in-place WebContents::Discard() (154 does), so a discard is a
// swap: a new WebContents for the same BrowserContext, hidden and with no
// renderer, takes the old one's navigation history with
// CopyStateFrom(needs_reload=true), is marked discarded and replaces the old
// one in the Shell (Shell::ReplaceWebContents(), port-memory-pressure.py);
// the old one, its frames and its share of the renderer go. Form contents
// and the scroll position do not survive, as in Chrome.
class ShellDiscarder {
 public:
  static constexpr char kSwitch[] = "rch-discard";
  static constexpr base::TimeDelta kMinInterval = base::Seconds(30);
  static constexpr char kTitleSuffix[] = " (unloaded to free memory)";

  // Null when the command line turns discarding off.
  static std::unique_ptr<ShellDiscarder> Create(
      ShellPlatformDelegate* delegate) {
    base::TimeDelta min_inactive = base::Minutes(5);
    const base::CommandLine* command_line =
        base::CommandLine::ForCurrentProcess();
    if (command_line->HasSwitch(kSwitch)) {
      const std::string value = command_line->GetSwitchValueASCII(kSwitch);
      int minutes = 0;
      if (value == "off") {
        LOG(ERROR) << "[RCH] discarding off";
        return nullptr;
      }
      if (base::StringToInt(value, &minutes) && minutes >= 0) {
        min_inactive = base::Minutes(minutes);
      } else {
        LOG(ERROR) << "[RCH] --" << kSwitch << "=" << value
                   << ": want minutes or off";
      }
    }
    return std::unique_ptr<ShellDiscarder>(
        new ShellDiscarder(delegate, min_inactive));
  }

  ~ShellDiscarder() { instance_ = nullptr; }

  ShellDiscarder(const ShellDiscarder&) = delete;
  ShellDiscarder& operator=(const ShellDiscarder&) = delete;

  static ShellDiscarder* Get() { return instance_; }

  void AddWindow(Shell* shell, gfx::AcceleratedWidget widget) {
    Entry& entry = entries_[shell];
    entry.widget = widget;
    entry.last_active = base::TimeTicks::Now();
    // Active only once Haiku says so: a window opened behind others, or while
    // the screen blanker holds the screen, never is.
    entry.active = false;
  }

  void RemoveWindow(Shell* shell) { entries_.erase(shell); }

  // The page's title while `shell` is unloaded, for its window; empty when
  // it is not.
  std::string DiscardedTitle(Shell* shell) const {
    auto it = entries_.find(shell);
    if (it == entries_.end() || !it->second.discarded)
      return std::string();
    return it->second.page + kTitleSuffix;
  }

  bool IsDiscarded(Shell* shell) const {
    auto it = entries_.find(shell);
    return it != entries_.end() && it->second.discarded;
  }

  // On the UI thread, from the BWindow's activation (CreatePlatformWindow()).
  void OnActivationChanged(Shell* shell, bool active) {
    auto it = entries_.find(shell);
    if (it == entries_.end())
      return;
    // Both edges: a window was in use until the moment it lost activation.
    it->second.last_active = base::TimeTicks::Now();
    it->second.active = active;
    WebContents* contents = shell->web_contents();
    if (!active || !it->second.discarded || contents == nullptr)
      return;
    it->second.discarded = false;
    NavigationEntry* entry = contents->GetController().GetLastCommittedEntry();
    LOG(ERROR) << "[RCH] reloading discarded "
               << (entry != nullptr ? entry->GetURL().spec() : "a page");
    // Put the replacement into the window and show it, which loads it
    // (WasShown() -> NavigationController::SetActive() -> LoadIfNecessary()).
    // Nothing else would: a Haiku window behind others stays VISIBLE to aura,
    // so no WasShown() ever comes by itself.
    delegate_->SetContents(shell);
    contents->GetController().LoadIfNecessary();
    delegate_->SetTitle(shell, contents->GetTitle());
  }

 private:
  struct Entry {
    gfx::AcceleratedWidget widget = gfx::kNullAcceleratedWidget;
    base::TimeTicks last_active;
    bool active = false;
    bool discarded = false;
    std::string page;  // What the window calls the page while it is unloaded.
  };

  ShellDiscarder(ShellPlatformDelegate* delegate, base::TimeDelta min_inactive)
      : delegate_(delegate),
        min_inactive_(min_inactive),
        listener_(FROM_HERE,
                  base::BindRepeating(&ShellDiscarder::OnMemoryPressure,
                                      base::Unretained(this))) {
    instance_ = this;
    LOG(ERROR) << "[RCH] discarding windows inactive for "
               << min_inactive_.InMinutes() << " min on critical memory";
  }

  void OnMemoryPressure(
      base::MemoryPressureListener::MemoryPressureLevel level) {
    if (level != base::MemoryPressureListener::MEMORY_PRESSURE_LEVEL_CRITICAL)
      return;
    const base::TimeTicks now = base::TimeTicks::Now();
    if (!last_discard_.is_null() && now - last_discard_ < kMinInterval)
      return;
    Shell* victim = nullptr;
    base::TimeTicks oldest;
    std::string skipped;  // Why each window was passed over, for the log.
    for (Shell* shell : Shell::windows()) {
      auto it = entries_.find(shell);
      WebContents* contents = shell->web_contents();
      const char* why = nullptr;
      if (it == entries_.end() || contents == nullptr)
        why = "untracked";
      else if (it->second.discarded)
        why = "unloaded";
      else if (it->second.active)
        why = "active";
      else if (now - it->second.last_active < min_inactive_)
        why = "recently active";
      else if (contents->IsLoading())
        why = "loading";
      else if (contents->IsCurrentlyAudible())
        why = "audible";
      else if (contents->IsBeingCaptured())
        why = "captured";
      else if (!contents->GetLastCommittedURL().SchemeIsHTTPOrHTTPS())
        why = "not http(s)";
      if (why != nullptr) {
        skipped += std::string(skipped.empty() ? "" : ", ") + why;
        continue;
      }
      if (victim == nullptr || it->second.last_active < oldest) {
        victim = shell;
        oldest = it->second.last_active;
      }
    }
    if (victim == nullptr) {
      // CRITICAL comes every 5 s while it lasts; say so once a minute.
      if (last_none_log_.is_null() ||
          now - last_none_log_ >= base::Minutes(1)) {
        last_none_log_ = now;
        LOG(ERROR) << "[RCH] memory is critical; no window to discard ("
                   << (skipped.empty() ? "no windows" : skipped) << ")";
      }
      return;
    }
    Entry& entry = entries_[victim];
    WebContents* old_contents = victim->web_contents();
    const GURL url = old_contents->GetLastCommittedURL();
    entry.page = base::UTF16ToUTF8(old_contents->GetTitle());
    if (entry.page.empty())
      entry.page = url.host();

    WebContents::CreateParams params(old_contents->GetBrowserContext());
    params.initially_hidden = true;
    params.desired_renderer_state =
        WebContents::CreateParams::kNoRendererProcess;
    std::unique_ptr<WebContents> fresh = WebContents::Create(params);
    fresh->GetController().CopyStateFrom(&old_contents->GetController(),
                                         /*needs_reload=*/true);
    fresh->SetWasDiscarded(true);

    // Before the swap: SetContents() must not show the new contents (that
    // would load it at once) and SetTitle() must keep the suffix.
    entry.discarded = true;
    auto toolbar = ToolbarWidgets().find(old_contents);
    if (toolbar != ToolbarWidgets().end()) {
      const gfx::AcceleratedWidget widget = toolbar->second;
      ToolbarWidgets().erase(toolbar);
      ToolbarWidgets()[fresh.get()] = widget;
    }
    aura::Window* old_view = old_contents->GetNativeView();
    std::unique_ptr<WebContents> old = victim->ReplaceWebContents(
        std::move(fresh));
    if (old_view != nullptr && old_view->parent() != nullptr)
      old_view->parent()->RemoveChild(old_view);
    old.reset();

    last_discard_ = now;
    LOG(ERROR) << "[RCH] memory is critical; discarded " << url.spec()
               << " (inactive " << (now - entry.last_active).InSeconds()
               << " s)";
    // In the window itself, until it is activated and reloads.
    delegate_->SetTitle(victim, victim->web_contents()->GetTitle());
    Notify(entry.page);
  }

  // One notification per discard, through Haiku's `notify`; each replaces
  // the last (same message ID).
  static void Notify(const std::string& page) {
    base::FilePath exe;
    base::PathService::Get(base::FILE_EXE, &exe);
    std::vector<std::string> argv = {
        "/bin/notify", "--type", "information", "--group", "R Chromium",
        "--messageID", "rchromium-discard", "--title",
        "A page was unloaded to free memory"};
    if (!exe.empty()) {
      // The launcher next to the binary carries the application icon.
      base::FilePath icon = exe.DirName().Append("rchromium.sh");
      if (!base::PathExists(icon))
        icon = exe;
      argv.push_back("--icon");
      argv.push_back(icon.value());
    }
    argv.push_back("\"" + page +
                   "\" was unloaded because memory is low. It loads again "
                   "when you switch to its window.");
    base::ThreadPool::PostTask(
        FROM_HERE,
        {base::MayBlock(), base::WithBaseSyncPrimitives(),
         base::TaskPriority::USER_VISIBLE},
        base::BindOnce(
            [](std::vector<std::string> argv) {
              base::Process process =
                  base::LaunchProcess(argv, base::LaunchOptions());
              int exit_code;
              if (process.IsValid())
                process.WaitForExit(&exit_code);  // Reaps it.
            },
            std::move(argv)));
  }

  static ShellDiscarder* instance_;

  raw_ptr<ShellPlatformDelegate> delegate_;
  const base::TimeDelta min_inactive_;
  std::map<Shell*, Entry> entries_;
  base::TimeTicks last_discard_;
  base::TimeTicks last_none_log_;
  base::MemoryPressureListener listener_;
};

ShellDiscarder* ShellDiscarder::instance_ = nullptr;

// The BWindow's activation, posted from its looper thread.
void OnShellWindowActivated(Shell* shell, bool active) {
  if (!base::Contains(Shell::windows(), shell))
    return;
  if (ShellDiscarder* discarder = ShellDiscarder::Get())
    discarder->OnActivationChanged(shell, active);
}

}  // namespace
#endif  // BUILDFLAG(IS_HAIKU)

struct ShellPlatformDelegate::ShellData {
  gfx::NativeWindow window;
#if BUILDFLAG(IS_HAIKU)
  // This Shell's own WindowTreeHost and BWindow. Declared before
  // close_observer so the observer unregisters from the host before the host
  // is destroyed.
  std::unique_ptr<ShellPlatformDataAura> aura;
  std::unique_ptr<ShellHostCloseObserver> close_observer;
  HaikuChromeClient* chrome = nullptr;
  gfx::AcceleratedWidget widget = gfx::kNullAcceleratedWidget;
  bool can_go_back = false;
  bool can_go_forward = false;
  bool is_loading = false;
#endif
};

struct ShellPlatformDelegate::PlatformData {
  std::unique_ptr<ShellPlatformDataAura> aura;
#if BUILDFLAG(IS_HAIKU)
  std::unique_ptr<ShellDiscarder> discarder;
#endif
};

ShellPlatformDelegate::ShellPlatformDelegate() = default;
ShellPlatformDelegate::~ShellPlatformDelegate() = default;

ShellPlatformDataAura* ShellPlatformDelegate::GetShellPlatformDataAura() {
  return platform_->aura.get();
}

#if BUILDFLAG(IS_HAIKU)
// An address or a file another application handed this browser (see
// ui::SetOpenURLCallback): a new window, in the profile every window here
// shares, as Command+N opens one.
static void OpenFromOtherApp(const std::string& text) {
  GURL url;
  if (!text.empty() && text[0] == '/') {
    url = net::FilePathToFileURL(base::FilePath(text));
  } else {
    url = AddressInputToURL(text);
  }
  ShellContentBrowserClient* client = ShellContentBrowserClient::Get();
  if (!url.is_valid() || client == nullptr ||
      client->browser_context() == nullptr) {
    return;
  }
  Shell::CreateNewWindow(client->browser_context(), url, nullptr, gfx::Size());
}
#endif

void ShellPlatformDelegate::Initialize(const gfx::Size& default_window_size) {
  platform_ = std::make_unique<PlatformData>();
  // No display::Screen here. 87's ShellPlatformDataAura did not make one and
  // this delegate had to; 114's does, through aura::ScopedScreenOzone, which
  // installs one only if none exists and calls the Initialize() that a bare
  // ScreenOzone needs. Constructing one here instead SEGVs at 0x0 before the
  // first window, which is how this comment came to be written.
  platform_->aura =
      std::make_unique<ShellPlatformDataAura>(default_window_size);
#if BUILDFLAG(IS_HAIKU)
  platform_->discarder = ShellDiscarder::Create(this);
  // Links and files from other applications open in a new window of this
  // browser (R Chromium as the default browser). Not in an installed web
  // app, whose windows have no toolbar to go elsewhere from.
  if (getenv("RCH_NO_TOOLBAR") == nullptr) {
    ui::SetOpenURLCallback(base::BindRepeating(&OpenFromOtherApp));
  }
#endif
}

void ShellPlatformDelegate::CreatePlatformWindow(
    Shell* shell,
    const gfx::Size& initial_size) {
  DCHECK(!base::Contains(shell_data_map_, shell));
  ShellData& shell_data = shell_data_map_[shell];

#if BUILDFLAG(IS_HAIKU)
  // One host -- one BWindow -- per Shell.
  //
  // Upstream shares the single host Initialize() created among every Shell,
  // because this delegate is the web-test configuration: the host is an
  // offscreen surface and a second Shell is a popup no one looks at. Here the
  // host is the browser window, and sharing it put a link's new window inside
  // the old one.
  //
  // The first Shell adopts the host Initialize() made rather than discarding
  // it; every later Shell gets a fresh one at its requested size.
  if (platform_->aura)
    shell_data.aura = std::move(platform_->aura);
  else
    shell_data.aura = std::make_unique<ShellPlatformDataAura>(initial_size);
  ShellPlatformDataAura* aura = shell_data.aura.get();
  shell_data.close_observer =
      std::make_unique<ShellHostCloseObserver>(shell, aura->host());
#else
  ShellPlatformDataAura* aura = platform_->aura.get();
#endif

  aura->ResizeWindow(initial_size);

#if BUILDFLAG(IS_HAIKU)
  // Native chrome goes on before the window is shown, so the first frame is
  // already the right size and the content does not jump. AttachBrowserChrome
  // also calls HaikuWindow::SetTopInset(), which grows the BWindow by the
  // toolbar height so the web content keeps the size Chromium asked for.
  //
  // RCH_NO_TOOLBAR=1 skips all of it, which is what an installed web app
  // sets: an app is a window onto one site and has no address to type.
  shell_data.widget = aura->host()->GetAcceleratedWidget();
  const bool without_toolbar = g_next_window_without_toolbar;
  g_next_window_without_toolbar = false;
  if (getenv("RCH_NO_TOOLBAR") == nullptr && !without_toolbar) {
    if (shell->web_contents())
      ToolbarWidgets()[shell->web_contents()] = shell_data.widget;
    shell_data.chrome = new HaikuChromeClient(shell);
    shell_data.chrome->ScheduleTestInstall();
    const int inset =
        ui::AttachBrowserChrome(shell_data.widget, shell_data.chrome);
    // Menu -> Passkeys... -> Change PIN works on this profile's passkeys.
    if (shell->web_contents()) {
      HaikuPasskeysAttach(
          shell->web_contents()->GetBrowserContext()->GetPath());
    }
    fprintf(stderr, "[RCH] AttachBrowserChrome widget=%lu inset=%d\n",
            static_cast<unsigned long>(shell_data.widget), inset);
  } else {
    fprintf(stderr, "[RCH] toolbar suppressed by RCH_NO_TOOLBAR\n");
  }
  // Which window was used last, for the discarder; with or without a
  // toolbar. The callback runs on the BWindow's looper thread.
  if (ShellDiscarder* discarder = ShellDiscarder::Get()) {
    discarder->AddWindow(shell, shell_data.widget);
    ui::SetWindowActivationCallback(
        shell_data.widget,
        base::BindRepeating(
            [](scoped_refptr<base::SingleThreadTaskRunner> ui_task_runner,
               Shell* shell, bool active) {
              ui_task_runner->PostTask(
                  FROM_HERE,
                  base::BindOnce(&OnShellWindowActivated, shell, active));
            },
            base::SingleThreadTaskRunner::GetCurrentDefault(), shell));
  }
#endif

  aura->ShowWindow();

  shell_data.window = aura->host()->window();
#if BUILDFLAG(IS_HAIKU)
  // See ShellContentFillLayoutManager above for why this is needed at all.
  shell_data.window->SetLayoutManager(
      std::make_unique<ShellContentFillLayoutManager>(shell_data.window));
#endif
}

gfx::NativeWindow ShellPlatformDelegate::GetNativeWindow(Shell* shell) {
  DCHECK(base::Contains(shell_data_map_, shell));
  ShellData& shell_data = shell_data_map_[shell];
  return shell_data.window;
}

void ShellPlatformDelegate::CleanUp(Shell* shell) {
  DCHECK(base::Contains(shell_data_map_, shell));
#if BUILDFLAG(IS_HAIKU)
  // The toolbar's BView outlives this, so the client object is left in place
  // and only stops pointing at the Shell. See the comment on the class.
  ShellData& shell_data = shell_data_map_[shell];
  if (shell_data.chrome != nullptr)
    shell_data.chrome->Detach();
  ToolbarWidgets().erase(shell->web_contents());
  ui::SetWindowActivationCallback(shell_data.widget,
                                  base::RepeatingCallback<void(bool)>());
  if (ShellDiscarder* discarder = ShellDiscarder::Get())
    discarder->RemoveWindow(shell);

  // Take the WebContents' window out of this Shell's root before the root --
  // and the BWindow behind it -- is destroyed with shell_data below.
  aura::Window* content = shell->web_contents()->GetNativeView();
  if (content != nullptr && content->parent() != nullptr)
    content->parent()->RemoveChild(content);
#endif
  shell_data_map_.erase(shell);
}

#if BUILDFLAG(IS_HAIKU)
namespace {

void FocusContentsSoon(Shell* shell, int attempts_left);

bool ShellIsAlive(Shell* shell) {
  return base::Contains(Shell::windows(), shell);
}

// Focus the page, retrying on later turns of the loop while there is still
// nothing focusable. RenderWidgetHostViewAura::Focus() is a no-op until the
// view has a focus client and its window can take focus, and the view itself
// is created and shown asynchronously, so the first attempt -- made from
// SetContents -- routinely comes too early.
void FocusContentsNow(Shell* shell, int attempts_left) {
  if (!ShellIsAlive(shell))
    return;
  WebContents* web_contents = shell->web_contents();
  if (web_contents == nullptr)
    return;
  RenderWidgetHostView* view = web_contents->GetRenderWidgetHostView();
  if (view != nullptr && view->HasFocus())
    return;
  web_contents->Focus();
  view = web_contents->GetRenderWidgetHostView();
  if (view != nullptr && view->HasFocus())
    return;
  if (attempts_left <= 0) {
    fprintf(stderr, "[RCH] web contents never took focus; view=%p\n",
            static_cast<void*>(view));
    return;
  }
  FocusContentsSoon(shell, attempts_left - 1);
}

void FocusContentsSoon(Shell* shell, int attempts_left) {
  // Spread the retries over real time: what is being waited for is the view's
  // creation and the host window's Show(), and posting without a delay would
  // burn every attempt in the same millisecond.
  base::SingleThreadTaskRunner::GetCurrentDefault()->PostDelayedTask(
      FROM_HERE, base::BindOnce(&FocusContentsNow, shell, attempts_left),
      base::Milliseconds(50));
}

}  // namespace
#endif  // BUILDFLAG(IS_HAIKU)

void ShellPlatformDelegate::SetContents(Shell* shell) {
  aura::Window* content = shell->web_contents()->GetNativeView();
#if BUILDFLAG(IS_HAIKU)
  aura::Window* parent = shell_data_map_[shell].aura->host()->window();
#else
  aura::Window* parent = platform_->aura->host()->window();
#endif
#if BUILDFLAG(IS_HAIKU)
  // A page the discarder just unloaded stays out of the window, and so
  // unloaded, until the window is activated
  // (ShellDiscarder::OnActivationChanged() calls this again). Even showing
  // its aura window would load it: WebContentsViewAura reports the window
  // VISIBLE and the navigation controller then reloads what it holds.
  if (ShellDiscarder* discarder = ShellDiscarder::Get()) {
    if (discarder->IsDiscarded(shell))
      return;
  }
#endif

  if (!parent->Contains(content))
    parent->AddChild(content);

  content->Show();

#if BUILDFLAG(IS_HAIKU)

  // Tell the WebContents it is visible. Nothing else does: upstream's aura
  // delegate is the web-test configuration, where there is no visible window
  // to report, and every configuration with a real window goes through
  // shell_platform_delegate_views instead, which Haiku does not build.
  // Without this the page never renders.
  shell->web_contents()->WasShown();

  // Nothing focuses the contents in this configuration either, and until the
  // page was clicked document.hasFocus() was false and every key was dropped.
  FocusContentsSoon(shell, 30);
#endif
}

void ShellPlatformDelegate::ResizeWebContent(Shell* shell,
                                             const gfx::Size& content_size) {
  shell->web_contents()->GetRenderWidgetHostView()->SetSize(content_size);
}

void ShellPlatformDelegate::EnableUIControl(Shell* shell,
                                            UIControl control,
                                            bool is_enabled) {
#if BUILDFLAG(IS_HAIKU)
  auto it = shell_data_map_.find(shell);
  if (it == shell_data_map_.end())
    return;
  ShellData& shell_data = it->second;
  switch (control) {
    case BACK_BUTTON:
      shell_data.can_go_back = is_enabled;
      break;
    case FORWARD_BUTTON:
      shell_data.can_go_forward = is_enabled;
      break;
    case STOP_BUTTON:
      // The toolbar has one button for reload and stop, and SetIsLoading()
      // already says which it should be.
      return;
  }
  ui::SetBrowserChromeNavState(shell_data.widget, shell_data.can_go_back,
                               shell_data.can_go_forward,
                               shell_data.is_loading);
#endif
}

void ShellPlatformDelegate::SetAddressBarURL(Shell* shell, const GURL& url) {
#if BUILDFLAG(IS_HAIKU)
  auto it = shell_data_map_.find(shell);
  if (it == shell_data_map_.end())
    return;
  ui::SetBrowserChromeAddress(it->second.widget, url.spec());
#endif
}

#if BUILDFLAG(IS_HAIKU)
namespace {

// Is this page something we could install as a Haiku application?
//
// Chrome answers this in chrome/browser/web_applications, which content_shell
// does not have and this port will not be growing. But everything the answer
// needs is in the content layer already: the manifest, and
// WebContents::DownloadImage() for its icons.
//
// The test below is Chrome's installability test minus the service worker.
// Chrome requires a fetch handler because an installed app there is expected
// to work offline; here an installed app is a Deskbar entry that launches
// content_shell at a URL, which is useful whether or not the site has a
// worker. Requiring one would rule out most of what a person would actually
// want to install on this machine.
bool IsInstallable(const blink::mojom::Manifest& manifest,
                   std::string* why_not) {
  if (blink::IsEmptyManifest(manifest)) {
    *why_not = "no manifest";
    return false;
  }
  if (!manifest.start_url.is_valid()) {
    *why_not = "no valid start_url";
    return false;
  }
  if (!manifest.name.has_value() && !manifest.short_name.has_value()) {
    *why_not = "no name or short_name";
    return false;
  }
  switch (manifest.display) {
    case blink::mojom::DisplayMode::kStandalone:
    case blink::mojom::DisplayMode::kFullscreen:
    case blink::mojom::DisplayMode::kMinimalUi:
      break;
    default:
      *why_not = "display is not standalone/fullscreen/minimal-ui";
      return false;
  }
  for (const auto& icon : manifest.icons) {
    if (!icon.src.is_valid())
      continue;
    for (const auto& purpose : icon.purpose) {
      if (purpose == blink::mojom::ManifestImageResource_Purpose::ANY ||
          purpose == blink::mojom::ManifestImageResource_Purpose::MASKABLE) {
        return true;
      }
    }
  }
  *why_not = "no usable icon";
  return false;
}

std::string AppNameOf(const blink::mojom::Manifest& manifest) {
  if (manifest.name.has_value())
    return base::UTF16ToUTF8(manifest.name.value());
  if (manifest.short_name.has_value())
    return base::UTF16ToUTF8(manifest.short_name.value());
  return std::string();
}

// A name that can be a directory and a Deskbar entry: no slashes, no leading
// dot, not empty, and short enough to read in a menu.
std::string SanitizeAppName(const std::string& name, const GURL& start_url) {
  std::string out;
  for (char c : name) {
    if (c == '/' || c == '\\' || c == ':' || c == '\n' || c == '\r' ||
        c == '\t') {
      out += ' ';
    } else if (static_cast<unsigned char>(c) < 0x20) {
      continue;
    } else {
      out += c;
    }
  }
  base::TrimWhitespaceASCII(out, base::TRIM_ALL, &out);
  while (!out.empty() && out[0] == '.')
    out.erase(0, 1);
  if (out.size() > 48)
    out.resize(48);
  base::TrimWhitespaceASCII(out, base::TRIM_ALL, &out);
  if (out.empty())
    out = start_url.host();
  if (out.empty())
    out = "Web App";
  return out;
}

// Where an installed app lives. ~/config/non-packaged/apps is the standard
// place for a user's own applications on Haiku.
base::FilePath AppDirFor(const std::string& app_name) {
  const char* home = getenv("HOME");
  if (home == nullptr)
    home = "/boot/home";
  return base::FilePath(home)
      .Append("config")
      .Append("non-packaged")
      .Append("apps")
      .Append(app_name);
}

// The launcher: a shell script that starts this very content_shell at the
// manifest's start_url with the toolbar off.
//
// A script rather than a copied binary. content_shell is 275 MB and an
// installed app is not a second browser; it is the same browser pointed at
// one URL. Tracker runs an executable script on double-click and Deskbar
// lists it, so a script is a first-class application here.
// A value as one single-quoted shell word. The app name comes from the
// site's web app manifest and the start URL is the site's own, and inside
// double quotes "$(...)" or a stray '"' in either would run as a command
// whenever the installed app is opened.
std::string ShellQuote(const std::string& value) {
  std::string out = "'";
  for (char c : value) {
    if (c == '\'')
      out += "'\\''";
    else
      out += c;
  }
  return out + "'";
}

bool WriteLauncher(const base::FilePath& dir,
                   const std::string& app_name,
                   const GURL& start_url,
                   std::string* error) {
  base::FilePath shell_path;
  if (!base::PathService::Get(base::FILE_EXE, &shell_path)) {
    *error = "cannot find my own path";
    return false;
  }

  std::string script;
  script += "#!/bin/sh\n";
  script += "# " + app_name + "\n";
  script += "#\n";
  script += "# Installed by R Chromium from " + start_url.spec() + "\n";
  script += "# Delete this directory to uninstall.\n";
  script += "\n";
  script += "SHELL_BIN=" + ShellQuote(shell_path.value()) + "\n";
  script += "[ -x \"$SHELL_BIN\" ] || SHELL_BIN=/boot/system/apps/RChromium/content_shell\n";
  script += "APPDIR=$(dirname \"$SHELL_BIN\")\n";
  script += "\n";
  script += "# Blink aborts without a fontconfig file and Haiku ships no /etc/fonts.\n";
  script += "if [ -z \"$FONTCONFIG_FILE\" ]; then\n";
  script += "\tif [ -r \"$APPDIR/rchromium-fonts.conf\" ]; then\n";
  script += "\t\tFONTCONFIG_FILE=\"$APPDIR/rchromium-fonts.conf\"\n";
  script += "\telse\n";
  script += "\t\tFONTCONFIG_FILE=/boot/home/rchromium-fonts.conf\n";
  script += "\tfi\n";
  script += "\texport FONTCONFIG_FILE\n";
  script += "fi\n";
  script += "\n";
  script += "# No toolbar: an installed app is a window onto one site.\n";
  script += "RCH_NO_TOOLBAR=1\n";
  script += "export RCH_NO_TOOLBAR\n";
  script += "\n";
  script += "# The window keeps the app's name rather than following the page.\n";
  script += "RCH_APP_NAME=" + ShellQuote(app_name) + "\n";
  script += "export RCH_APP_NAME\n";
  script += "\n";
  script += "# 256 descriptors is a low ceiling for a browser: every shared\n";
  script += "# memory region here costs two, and a page that fetches a hundred\n";
  script += "# ES modules at once wants a few hundred.\n";
  script += "ulimit -n 8192 2>/dev/null\n";
  script += "\n";
  script += "exec \"$SHELL_BIN\" \\\n";
  script += "\t--ozone-platform=haiku \\\n";
  script += "\t--single-process \\\n";
  script += "\t--disable-gpu \\\n";
  script += "\t--in-process-gpu \\\n";
  script += "\t--disable-gpu-compositing \\\n";
  // --data-path, not --user-data-dir: that is Chrome's switch and
  // content_shell ignores it, which in 87 left every installed app sharing
  // the browser's profile.
  script += "\t--data-path=" + ShellQuote(dir.value() + "/profile") + " \\\n";
  script += "\t" + ShellQuote(start_url.spec()) + " \"$@\"\n";

  const base::FilePath launcher = dir.Append(app_name);
  if (!base::WriteFile(launcher, script)) {
    *error = "cannot write " + launcher.value();
    return false;
  }
  if (chmod(launcher.value().c_str(), 0755) != 0) {
    *error = "cannot chmod " + launcher.value();
    return false;
  }
  return true;
}

void OnManifest(gfx::AcceleratedWidget widget,
                const GURL& page_url,
                const GURL& manifest_url,
                blink::mojom::ManifestPtr manifest) {
  if (!manifest) {
    ui::SetBrowserChromeInstallable(widget, false, std::string());
    return;
  }
  std::string why_not;
  const bool ok = IsInstallable(*manifest, &why_not);
  const std::string name = AppNameOf(*manifest);
  fprintf(stderr,
          "[RCH] manifest page=%s url=%s installable=%d name=\"%s\" "
          "start=%s display=%d icons=%zu%s%s\n",
          page_url.spec().c_str(), manifest_url.spec().c_str(), ok ? 1 : 0,
          name.c_str(), manifest->start_url.spec().c_str(),
          static_cast<int>(manifest->display), manifest->icons.size(),
          ok ? "" : " why=", ok ? "" : why_not.c_str());
  fflush(stderr);
  ui::SetBrowserChromeInstallable(widget, ok, name);
}

// The icon to install with. Prefer the largest square one the manifest
// declares; Haiku wants 32x32 and 16x16 and downscaling a big icon beats
// upscaling a small one. A manifest may declare "any" as its size, which
// means a vector -- take those first, since they rasterise to whatever is
// asked for.
GURL BestIconUrl(const blink::mojom::Manifest& manifest) {
  GURL best;
  int best_area = -1;
  for (const auto& icon : manifest.icons) {
    if (!icon.src.is_valid())
      continue;
    bool usable = false;
    for (const auto& purpose : icon.purpose) {
      if (purpose == blink::mojom::ManifestImageResource_Purpose::ANY ||
          purpose == blink::mojom::ManifestImageResource_Purpose::MASKABLE) {
        usable = true;
        break;
      }
    }
    if (!usable)
      continue;
    if (icon.sizes.empty()) {
      // "any" -- a vector. Nothing beats it.
      return icon.src;
    }
    for (const auto& size : icon.sizes) {
      if (size.width() != size.height())
        continue;
      const int area = size.width() * size.height();
      if (area > best_area) {
        best_area = area;
        best = icon.src;
      }
    }
  }
  // Nothing square: take the first usable one rather than none.
  if (!best.is_valid()) {
    for (const auto& icon : manifest.icons) {
      if (icon.src.is_valid())
        return icon.src;
    }
  }
  return best;
}

// Hand the downloaded icon to the BeAPI side, which scales it and writes the
// file's icon attributes. SkColor is 0xAARRGGBB non-premultiplied, which is
// exactly what SetFileIcon() documents wanting, so neither side has to know
// the other's bitmap type.
void OnIconDownloaded(const base::FilePath& launcher,
                      int /*id*/,
                      int http_status_code,
                      const GURL& image_url,
                      const std::vector<SkBitmap>& bitmaps,
                      const std::vector<gfx::Size>& /*sizes*/) {
  if (bitmaps.empty()) {
    fprintf(stderr, "[RCH] icon download failed (%d) for %s\n",
            http_status_code, image_url.spec().c_str());
    fflush(stderr);
    return;
  }
  const SkBitmap* best = &bitmaps[0];
  for (const SkBitmap& bitmap : bitmaps) {
    if (bitmap.width() * bitmap.height() > best->width() * best->height())
      best = &bitmap;
  }
  const int w = best->width();
  const int h = best->height();
  if (w <= 0 || h <= 0)
    return;

  std::vector<uint32_t> argb(static_cast<size_t>(w) * h);
  for (int y = 0; y < h; ++y) {
    for (int x = 0; x < w; ++x)
      argb[static_cast<size_t>(y) * w + x] = best->getColor(x, y);
  }

  const bool ok = ui::SetFileIcon(launcher.value(), argb.data(), w, h);
  fprintf(stderr, "[RCH] icon %dx%d -> %s: %s\n", w, h,
          launcher.value().c_str(), ok ? "set" : "FAILED");
  fflush(stderr);
}

// Put the app in Deskbar's Applications menu.
//
// Deskbar does not scan ~/config/non-packaged/apps. It lists what is in
// ~/config/settings/deskbar/menu/Applications, which is a directory of
// symlinks. Writing the launcher without this leaves an app that exists and
// cannot be found.
bool LinkIntoDeskbar(const base::FilePath& launcher,
                     const std::string& app_name,
                     std::string* error) {
  const char* home = getenv("HOME");
  if (home == nullptr)
    home = "/boot/home";
  const base::FilePath menu = base::FilePath(home)
                                  .Append("config")
                                  .Append("settings")
                                  .Append("deskbar")
                                  .Append("menu")
                                  .Append("Applications");
  base::File::Error mkdir_error = base::File::FILE_OK;
  if (!base::CreateDirectoryAndGetError(menu, &mkdir_error)) {
    *error = "cannot create " + menu.value();
    return false;
  }
  const base::FilePath link = menu.Append(app_name);
  // Replace an older link to the same app rather than failing on it.
  unlink(link.value().c_str());
  if (symlink(launcher.value().c_str(), link.value().c_str()) != 0) {
    *error = "cannot link " + link.value();
    return false;
  }
  return true;
}

// Second half of the install: the manifest is asked for again at the moment
// the button is pressed rather than cached, because the page may have
// navigated since the button appeared and installing the previous site's app
// would be a surprise.
void OnManifestForInstall(WebContents* web_contents,
                          const blink::mojom::Manifest& manifest) {
  std::string why_not;
  if (!IsInstallable(manifest, &why_not)) {
    fprintf(stderr, "[RCH] install refused: %s\n", why_not.c_str());
    fflush(stderr);
    return;
  }
  const std::string app_name =
      SanitizeAppName(AppNameOf(manifest), manifest.start_url);
  const base::FilePath dir = AppDirFor(app_name);

  base::File::Error mkdir_error = base::File::FILE_OK;
  if (!base::CreateDirectoryAndGetError(dir, &mkdir_error)) {
    fprintf(stderr, "[RCH] install failed: cannot create %s (%d)\n",
            dir.value().c_str(), static_cast<int>(mkdir_error));
    fflush(stderr);
    return;
  }

  std::string error;
  if (!WriteLauncher(dir, app_name, manifest.start_url, &error)) {
    fprintf(stderr, "[RCH] install failed: %s\n", error.c_str());
    fflush(stderr);
    return;
  }

  const base::FilePath launcher = dir.Append(app_name);

  std::string link_error;
  const bool linked = LinkIntoDeskbar(launcher, app_name, &link_error);
  fprintf(stderr, "[RCH] installed \"%s\" -> %s (deskbar: %s)\n",
          app_name.c_str(), launcher.value().c_str(),
          linked ? "listed" : link_error.c_str());
  fflush(stderr);

  // The icon comes after: the app is already usable without one, and a
  // download that fails should not fail the install.
  const GURL icon_url = BestIconUrl(manifest);
  if (icon_url.is_valid() && web_contents != nullptr) {
    web_contents->DownloadImage(
        icon_url, /*is_favicon=*/false, /*preferred_size=*/gfx::Size(128, 128),
        /*max_bitmap_size=*/512, /*bypass_cache=*/false,
        base::BindOnce(&OnIconDownloaded, launcher));
  }
}

}  // namespace
#endif  // BUILDFLAG(IS_HAIKU)

void ShellPlatformDelegate::SetIsLoading(Shell* shell, bool loading) {
#if BUILDFLAG(IS_HAIKU)
  auto it = shell_data_map_.find(shell);
  if (it == shell_data_map_.end())
    return;
  ShellData& shell_data = it->second;
  shell_data.is_loading = loading;
  if (shell_data.chrome != nullptr)
    shell_data.chrome->SetLoading(loading);
  ui::SetBrowserChromeNavState(shell_data.widget, shell_data.can_go_back,
                               shell_data.can_go_forward, loading);

  // Ask once per load, when the load finishes. The manifest comes from the
  // renderer and answers on the UI thread; asking earlier gets the manifest
  // of whatever was there before.
  if (!loading && shell->web_contents() != nullptr) {
    WebContents* contents = shell->web_contents();
    const GURL page_url = contents->GetLastCommittedURL();
    ManifestManagerHost::GetOrCreateForPage(contents->GetPrimaryPage())
        ->GetManifest(
            base::BindOnce(&OnManifest, shell_data.widget, page_url));
  }
#endif
}

void ShellPlatformDelegate::SetTitle(Shell* shell,
                                     const std::u16string& title) {
#if BUILDFLAG(IS_HAIKU)
  auto it = shell_data_map_.find(shell);
  if (it == shell_data_map_.end())
    return;
  ui::SetBrowserChromeTitle(it->second.widget, base::UTF16ToUTF8(title));

  // And the window itself, which is what the window tab and Deskbar show.
  //
  // An installed web app is launched with RCH_APP_NAME and keeps that name
  // whatever the page calls itself: it is one application, and a window that
  // renames itself as the user moves around inside it does not look like one.
  // A browser window follows the page.
  //
  // While the discarder has the page unloaded the window says so, under the
  // page's title, whatever the replacement reports.
  const char* app_name = getenv("RCH_APP_NAME");
  std::string window_title = app_name != nullptr && app_name[0] != '\0'
                                 ? std::string(app_name)
                                 : base::UTF16ToUTF8(title);
  if (ShellDiscarder* discarder = ShellDiscarder::Get()) {
    const std::string discarded = discarder->DiscardedTitle(shell);
    if (!discarded.empty())
      window_title = discarded;
  }
  ui::SetNativeWindowTitle(it->second.widget, window_title);
#endif
}

void ShellPlatformDelegate::MainFrameCreated(Shell* shell) {}

#if BUILDFLAG(IS_HAIKU)
gfx::AcceleratedWidget GetHaikuToolbarWidget(WebContents* web_contents) {
  auto it = ToolbarWidgets().find(web_contents);
  return it == ToolbarWidgets().end() ? gfx::kNullAcceleratedWidget
                                      : it->second;
}

void SetNextHaikuWindowWithoutToolbar() {
  g_next_window_without_toolbar = true;
}
#endif

bool ShellPlatformDelegate::DestroyShell(Shell* shell) {
  return false;  // Shell destroys itself.
}

}  // namespace content
