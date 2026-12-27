#!/usr/bin/env python3
"""Passkeys: R Chromium's own platform authenticator for WebAuthn (114).

There was nothing on Haiku for a WebAuthn request to reach -- no platform
authenticator, and a HID service that finds no security keys
(port-hid-haiku.py) -- so a site's navigator.credentials.create() or get()
waited for its timeout (minutes) and isUserVerifyingPlatformAuthenticator-
Available() said false. This wires in content/shell/browser/haiku_passkeys.cc
(from files/): a platform authenticator whose keys live in the Haiku KeyStore,
wrapped under a key derived from an R Chromium PIN, which is also the user
verification. The dialogs and the KeyStore calls are
haiku_port/ozone/haiku_passkeys_beapi.cc. The 154 port
(renkuos-rchromium-arm64, port-shell-passkeys.py) has the same design; the
hooks differ because 114's content API does:

- device/fido/fido_discovery_factory.{h,cc}: 114 has no
  AuthenticatorRequestClientDelegate::CreatePlatformDiscoveries(), and its
  factory makes a kInternal discovery only on macOS and ChromeOS. On Haiku
  the factory takes one from a callback, which the request's delegate sets
  in ConfigureCable() -- called for every request, with the request's own
  factory, before any discovery is made.
- content/shell: the sources, their deps, and
  ShellContentBrowserClient::GetWebAuthenticationRequestDelegate(), which
  hands each request a HaikuPasskeyRequestDelegate. That delegate also ends
  at once (NotAllowedError) a request nothing here can serve.
- content/browser/webauth/authenticator_common_impl.cc:
  isUserVerifyingPlatformAuthenticatorAvailable() says true on Haiku.
  (isConditionalMediationAvailable() already says false off macOS and
  Windows: there is no passkey list in a page's sign-in field.)
- content/public/browser/authenticator_request_client_delegate.cc
  (WebAuthenticationDelegate::SupportsResidentKeys): resident (discoverable)
  credentials are supported -- without that, content turns residentKey
  "required" away before an authenticator sees it.

Usage: port-shell-passkeys.py <chromium src>. Idempotent; DRIFTED and exit 1
when an anchor is gone.
"""
import sys

src = sys.argv[1]


def patch(path, marker, edits):
    full = "%s/%s" % (src, path)
    s = open(full).read()
    if marker in s:
        print("  %s: already applied" % path)
        return
    for old, new in edits:
        n = s.count(old)
        if n != 1:
            print("  %s: DRIFTED (%r found %d times)" % (path, old[:70], n))
            sys.exit(1)
        s = s.replace(old, new, 1)
    open(full, "w").write(s)
    print("  %s: patched" % path)


patch("device/fido/fido_discovery_factory.h", "haiku_platform_discovery", [
    ('#include "base/component_export.h"\n',
     '#include "base/component_export.h"\n'
     '#include "base/functional/callback.h"\n'),
    ('  void set_network_context(network::mojom::NetworkContext*);\n',
     '  void set_network_context(network::mojom::NetworkContext*);\n'
     '\n'
     '#if BUILDFLAG(IS_HAIKU)\n'
     '  // R Chromium passkeys (content/shell/browser/haiku_passkeys.cc): the\n'
     '  // kInternal discovery, which nothing in device/fido has for Haiku.\n'
     '  // Set by the request\'s AuthenticatorRequestClientDelegate.\n'
     '  void set_haiku_platform_discovery(\n'
     '      base::RepeatingCallback<std::unique_ptr<FidoDiscoveryBase>()>\n'
     '          factory) {\n'
     '    haiku_platform_discovery_ = std::move(factory);\n'
     '  }\n'
     '#endif\n'),
    ('  base::flat_set<VidPid> hid_ignore_list_;\n};\n',
     '  base::flat_set<VidPid> hid_ignore_list_;\n'
     '#if BUILDFLAG(IS_HAIKU)\n'
     '  base::RepeatingCallback<std::unique_ptr<FidoDiscoveryBase>()>\n'
     '      haiku_platform_discovery_;\n'
     '#endif\n'
     '};\n'),
])

patch("device/fido/fido_discovery_factory.cc", "haiku_platform_discovery", [
    ('    case FidoTransportProtocol::kInternal: {\n'
     '#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_CHROMEOS)\n'
     '      return MaybeCreatePlatformDiscovery();\n'
     '#else\n',
     '    case FidoTransportProtocol::kInternal: {\n'
     '#if BUILDFLAG(IS_MAC) || BUILDFLAG(IS_CHROMEOS)\n'
     '      return MaybeCreatePlatformDiscovery();\n'
     '#elif BUILDFLAG(IS_HAIKU)\n'
     '      // R Chromium passkeys.\n'
     '      if (haiku_platform_discovery_) {\n'
     '        return SingleDiscovery(haiku_platform_discovery_.Run());\n'
     '      }\n'
     '      return {};\n'
     '#else\n'),
])

patch("content/browser/webauth/authenticator_common_impl.cc",
      "R Chromium passkeys", [
    ('#elif BUILDFLAG(IS_CHROMEOS)\n'
     '  IsUVPlatformAuthenticatorAvailable(std::move(uma_decorated_callback));\n'
     '#else\n'
     '  std::move(uma_decorated_callback).Run(false);\n',
     '#elif BUILDFLAG(IS_CHROMEOS)\n'
     '  IsUVPlatformAuthenticatorAvailable(std::move(uma_decorated_callback));\n'
     '#elif BUILDFLAG(IS_HAIKU)\n'
     '  // R Chromium passkeys (content/shell/browser/haiku_passkeys.cc): always\n'
     '  // there, verifying the user with the R Chromium PIN.\n'
     '  std::move(uma_decorated_callback).Run(true);\n'
     '#else\n'
     '  std::move(uma_decorated_callback).Run(false);\n'),
])

patch("content/public/browser/authenticator_request_client_delegate.cc",
      "R Chromium passkeys", [
    ('bool WebAuthenticationDelegate::SupportsResidentKeys(\n'
     '    RenderFrameHost* render_frame_host) {\n',
     'bool WebAuthenticationDelegate::SupportsResidentKeys(\n'
     '    RenderFrameHost* render_frame_host) {\n'
     '#if BUILDFLAG(IS_HAIKU)\n'
     '  // R Chromium passkeys are discoverable credentials.\n'
     '  return true;\n'
     '#endif\n'),
])

patch("content/shell/BUILD.gn", "haiku_passkeys.cc", [
    ('        "browser/haiku_download_ui.cc",\n'
     '        "browser/haiku_download_ui.h",\n',
     '        "browser/haiku_download_ui.cc",\n'
     '        "browser/haiku_download_ui.h",\n'
     '        "browser/haiku_passkeys.cc",\n'
     '        "browser/haiku_passkeys.h",\n'),
    ('        "//haiku_port/ozone",\n'
     '        "//third_party/blink/public/common",\n',
     '        "//haiku_port/ozone",\n'
     '        "//third_party/blink/public/common",\n'
     '\n'
     '        # R Chromium passkeys (browser/haiku_passkeys.cc).\n'
     '        "//components/cbor",\n'
     '        "//crypto",\n'
     '        "//device/fido",\n'
     '        "//third_party/boringssl",\n'),
])

patch("content/shell/browser/shell_content_browser_client.h",
      "GetWebAuthenticationRequestDelegate", [
    ('  std::string GetUserAgent() override;\n#if BUILDFLAG(IS_HAIKU)\n',
     '  std::string GetUserAgent() override;\n#if BUILDFLAG(IS_HAIKU)\n'
     '  // R Chromium passkeys (haiku_passkeys.h).\n'
     '  std::unique_ptr<AuthenticatorRequestClientDelegate>\n'
     '  GetWebAuthenticationRequestDelegate(\n'
     '      RenderFrameHost* render_frame_host) override;\n'),
])

patch("content/shell/browser/shell_content_browser_client.cc",
      "HaikuPasskeyRequestDelegate", [
    ('#include "content/shell/browser/shell.h"\n',
     '#include "content/shell/browser/shell.h"\n'
     '#if BUILDFLAG(IS_HAIKU)\n'
     '#include "content/public/browser/authenticator_request_client_delegate.h"\n'
     '#include "content/public/browser/browser_context.h"\n'
     '#include "content/public/browser/render_frame_host.h"\n'
     '#include "content/shell/browser/haiku_passkeys.h"\n'
     '#endif\n'),
    ('bool ShellContentBrowserClient::HandleExternalProtocol(\n',
     '// R Chromium passkeys: the built-in platform authenticator, keys in the\n'
     '// Haiku KeyStore, the PIN lock state in the profile.\n'
     'std::unique_ptr<AuthenticatorRequestClientDelegate>\n'
     'ShellContentBrowserClient::GetWebAuthenticationRequestDelegate(\n'
     '    RenderFrameHost* render_frame_host) {\n'
     '  return std::make_unique<HaikuPasskeyRequestDelegate>(\n'
     '      render_frame_host->GetBrowserContext()->GetPath());\n'
     '}\n'
     '\n'
     'bool ShellContentBrowserClient::HandleExternalProtocol(\n'),
])
