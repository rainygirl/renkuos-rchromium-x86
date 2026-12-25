// Copyright 2026 The Chromium Authors
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#ifndef CONTENT_SHELL_BROWSER_SHELL_ADDRESS_INPUT_H_
#define CONTENT_SHELL_BROWSER_SHELL_ADDRESS_INPUT_H_

#include <string>

class GURL;

namespace content {

// What the text typed into the address field opens: the address it names, or
// a Google search for it when it does not look like one. A small version of
// Chrome's AutocompleteInput rules, which live in components/omnibox and are
// not in content_shell. Invalid for blank text.
GURL AddressInputToURL(const std::string& text);

}  // namespace content

#endif  // CONTENT_SHELL_BROWSER_SHELL_ADDRESS_INPUT_H_
