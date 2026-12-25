#!/usr/bin/env python3
"""Compile the address-field and image-menu sources into content_shell
(Chromium 114).

- shell_address_input.cc: text in the address field that is not an address
  becomes a Google search.
- shell_web_contents_view_delegate_haiku.cc: "Save image" on a right-clicked
  image, instead of upstream's empty aura delegate.

Both come from files/. After port-shell-chrome.py, whose Haiku block it adds
to.

Usage: port-shell-address-image.py <chromium src>. Idempotent.
"""
import sys

gn = "%s/content/shell/BUILD.gn" % sys.argv[1]
s = open(gn).read()
if "shell_address_input.cc" in s:
    print("  content/shell/BUILD.gn: address input already listed")
else:
    old = ('      deps += [\n'
           '        "//haiku_port/ozone",\n')
    assert s.count(old) == 1, s.count(old)
    s = s.replace(old,
                  '      sources -=\n'
                  '          [ "browser/shell_web_contents_view_delegate_aura.cc" ]\n'
                  '      sources += [\n'
                  '        "browser/shell_address_input.cc",\n'
                  '        "browser/shell_address_input.h",\n'
                  '        "browser/shell_web_contents_view_delegate_haiku.cc",\n'
                  '      ]\n' + old, 1)
    open(gn, "w").write(s)
    print("  content/shell/BUILD.gn: address input and image menu added")
