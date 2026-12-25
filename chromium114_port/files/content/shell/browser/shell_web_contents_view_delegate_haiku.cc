// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

// The page's context menu. Upstream's aura shell has none; on Haiku a right
// click on an image offers to save it, which goes through the download
// manager to ~/Downloads like any other download.

#include <memory>
#include <string>

#include "base/functional/bind.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "content/public/browser/context_menu_params.h"
#include "content/public/browser/global_routing_id.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/web_contents.h"
#include "content/public/browser/web_contents_view_delegate.h"
#include "content/public/common/referrer.h"
#include "content/shell/browser/shell_web_contents_view_delegate_creator.h"
#include "haiku_port/ozone/haiku_browser_chrome.h"
#include "third_party/blink/public/mojom/context_menu/context_menu.mojom.h"
#include "ui/aura/window.h"
#include "ui/aura/window_tree_host.h"
#include "ui/gfx/geometry/point.h"
#include "ui/gfx/geometry/point_conversions.h"
#include "url/gurl.h"

namespace content {

namespace {

void SaveImage(base::WeakPtr<WebContents> web_contents,
               GlobalRenderFrameHostId frame_id,
               const GURL& url,
               const Referrer& referrer,
               const std::u16string& suggested_filename) {
  if (!web_contents) {
    return;
  }
  // The frame may have gone while the menu was open.
  RenderFrameHost* frame = RenderFrameHost::FromID(frame_id);
  if (!frame) {
    frame = web_contents->GetPrimaryMainFrame();
  }
  web_contents->SaveFrameWithHeaders(url, referrer, /*headers=*/std::string(),
                                     suggested_filename, frame);
}

class ShellWebContentsViewDelegateHaiku : public WebContentsViewDelegate {
 public:
  explicit ShellWebContentsViewDelegateHaiku(WebContents* web_contents)
      : web_contents_(web_contents) {}

  void ShowContextMenu(RenderFrameHost& render_frame_host,
                       const ContextMenuParams& params) override {
    if (params.media_type != blink::mojom::ContextMenuDataMediaType::kImage ||
        !params.has_image_contents || !params.src_url.is_valid()) {
      return;
    }
    aura::Window* view = web_contents_->GetNativeView();
    if (!view || !view->GetHost()) {
      return;
    }
    const GURL& page =
        params.frame_url.is_valid() ? params.frame_url : params.page_url;
    ui::HaikuShowImageMenu(
        view->GetHost()->GetAcceleratedWidget(),
        gfx::ScaleToRoundedPoint(gfx::Point(params.x, params.y),
                                 view->GetHost()->device_scale_factor()),
        base::BindOnce(
            &SaveImage, web_contents_->GetWeakPtr(),
            render_frame_host.GetGlobalId(), params.src_url,
            Referrer::SanitizeForRequest(
                params.src_url,
                Referrer(page.GetAsReferrer(), params.referrer_policy)),
            params.suggested_filename));
  }

 private:
  raw_ptr<WebContents> web_contents_;
};

}  // namespace

std::unique_ptr<WebContentsViewDelegate> CreateShellWebContentsViewDelegate(
    WebContents* web_contents) {
  return std::make_unique<ShellWebContentsViewDelegateHaiku>(web_contents);
}

}  // namespace content
