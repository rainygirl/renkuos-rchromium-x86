// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include "content/shell/browser/shell_address_input.h"

#include <algorithm>

#include "base/strings/escape.h"
#include "base/strings/string_util.h"
#include "net/base/registry_controlled_domains/registry_controlled_domain.h"
#include "net/base/url_util.h"
#include "url/gurl.h"

namespace content {

namespace {

GURL SearchURL(const std::string& text) {
  return GURL("https://www.google.com/search?q=" +
              base::EscapeQueryParamValue(text, /*use_plus=*/true));
}

bool IsDigits(const std::string& text) {
  return !text.empty() && std::all_of(text.begin(), text.end(), [](char c) {
    return base::IsAsciiDigit(c);
  });
}

// Names of machines on the local network, which no public registry lists.
bool HasLocalSuffix(const std::string& host) {
  static const char* const kSuffixes[] = {".local", ".lan",  ".home",
                                          ".internal", ".test", ".localhost",
                                          ".home.arpa"};
  for (const char* suffix : kSuffixes) {
    if (base::EndsWith(host, suffix, base::CompareCase::INSENSITIVE_ASCII)) {
      return true;
    }
  }
  return false;
}

}  // namespace

GURL AddressInputToURL(const std::string& input) {
  std::string text;
  base::TrimWhitespaceASCII(input, base::TRIM_ALL, &text);
  if (text.empty()) {
    return GURL();
  }
  if (text[0] == '/') {
    return GURL("file://" + text);
  }

  const bool has_space = text.find_first_of(" \t\r\n") != std::string::npos;
  const size_t colon = text.find(':');
  const GURL as_typed(text);
  if (colon != std::string::npos && as_typed.is_valid() &&
      as_typed.has_scheme()) {
    // "scheme://..." is an address whatever the scheme: the ones Chromium
    // does not know (slack://) go to Haiku.
    if (text.compare(colon, 3, "://") == 0) {
      return as_typed;
    }
    static const char* const kSchemes[] = {
        "about", "blob",   "chrome", "data",   "file",       "http",
        "https", "magnet", "mailto", "tel",    "javascript", "view-source"};
    const std::string scheme(as_typed.scheme());
    if (!has_space &&
        std::any_of(std::begin(kSchemes), std::end(kSchemes),
                    [&scheme](const char* s) { return scheme == s; })) {
      return as_typed;
    }
    // Anything else is "host:port", or words with a colon in them.
  }

  // The host, with a port perhaps, is what comes before the path.
  const size_t end = text.find_first_of("/?#");
  const std::string authority = text.substr(0, end);
  if (authority.empty() ||
      authority.find_first_of(" \t\r\n@") != std::string::npos) {
    return SearchURL(text);
  }
  const bool ipv6 = authority[0] == '[';
  const size_t port_at = ipv6 ? authority.find("]:") : authority.find(':');
  const bool has_port =
      port_at != std::string::npos &&
      IsDigits(authority.substr(port_at + (ipv6 ? 2 : 1)));
  if (port_at != std::string::npos && !has_port) {
    return SearchURL(text);
  }

  const GURL url("https://" + text);
  if (!url.is_valid()) {
    return SearchURL(text);
  }
  const GURL local_url("http://" + text);
  const std::string host(url.host());
  if (url.HostIsIPAddress()) {
    // GURL reads "3.14" as 3.0.0.14; only a full address counts.
    return ipv6 || std::count(authority.begin(), authority.end(), '.') == 3
               ? local_url
               : SearchURL(text);
  }
  if (net::IsLocalhost(url) || HasLocalSuffix(host)) {
    return local_url;
  }
  if (net::registry_controlled_domains::HostHasRegistryControlledDomain(
          host, net::registry_controlled_domains::EXCLUDE_UNKNOWN_REGISTRIES,
          net::registry_controlled_domains::EXCLUDE_PRIVATE_REGISTRIES)) {
    return url;
  }
  // "router:8080" and "router/" name a machine; "router" and "and/or" are
  // words.
  if (has_port || (end != std::string::npos && text.substr(end) == "/")) {
    return local_url;
  }
  return SearchURL(text);
}

}  // namespace content
