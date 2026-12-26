#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Compiles content blocker JSON files with WebKitGTK's content blocker
# compiler (the same WebCore code Kite's WebKit uses), to check that
# shields-convert's output is accepted:
#
#   check-rules.py FILE.json...
#
# Needs WebKitGTK 4.1 and PyGObject.
import sys, time, tempfile
import gi
gi.require_version("WebKit2", "4.1")
from gi.repository import GLib, WebKit2

store = WebKit2.UserContentFilterStore.new(tempfile.mkdtemp())
loop = GLib.MainLoop()
failed = 0
for path in sys.argv[1:]:
    data = open(path, "rb").read()
    result = {}
    def done(source, res, result=result):
        try:
            result["filter"] = source.save_finish(res)
        except GLib.Error as e:
            result["error"] = e.message
        loop.quit()
    start = time.time()
    store.save(path, GLib.Bytes.new(data), None, done)
    loop.run()
    took = time.time() - start
    if "error" in result:
        failed += 1
        print("FAIL %s (%.1f s): %s" % (path, took, result["error"]))
    else:
        print("ok   %s: %d bytes compiled in %.1f s" % (path, len(data), took))
sys.exit(1 if failed else 0)
