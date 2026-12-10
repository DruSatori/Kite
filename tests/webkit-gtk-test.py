#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Runs Shields' pieces in WebKitGTK, which shares WebCore's content blockers
# and user scripts with Kite's WebKit: a page served from 127.0.0.1 under a
# youtube.com address gets a content rule list and the scriptlet scripts the
# way Kite adds them, and reports what got through.
#
#   webkit-gtk-test.py SCRIPTLETS.js
#
# Needs WebKitGTK 4.1, PyGObject and a display (Xvfb works).
import http.server, json, sys, tempfile, threading
import gi
gi.require_version("Gtk", "3.0")
gi.require_version("WebKit2", "4.1")
from gi.repository import GLib, Gtk, WebKit2

runtime = open(sys.argv[1]).read()

class Handler(http.server.BaseHTTPRequestHandler):
    def do_GET(self):
        body = b"x"
        ctype = "text/plain"
        if self.path.startswith("/ad.png") or self.path.startswith("/ok.png"):
            body = bytes.fromhex("89504e470d0a1a0a0000000d49484452000000010000000108060000001f15c4890000000d4944415478da63f8ffff3f0005fe02fea7d6a4c50000000049454e44ae426082")
            ctype = "image/png"
        self.send_response(200)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)
    def log_message(self, *args):
        pass

server = http.server.HTTPServer(("127.0.0.1", 0), Handler)
threading.Thread(target=server.serve_forever, daemon=True).start()
port = server.server_address[1]

page = """<!doctype html><html><body>
<div class="ad-banner">ad</div><div class="content">content</div><div id="keep" class="ad-banner">kept</div>
<script>
var data = JSON.parse('{"playerResponse":{"adPlacements":[1],"videoDetails":{"id":1}}}');
var results = { pruned: !("adPlacements" in data.playerResponse),
                videoKept: !!data.playerResponse.videoDetails,
                queueGone: !("__kiteShieldsQueue" in window) };
function img(src, key, done) {
  var i = new Image(); i.onload = function () { results[key] = "loaded"; done(); };
  i.onerror = function () { results[key] = "blocked"; done(); }; i.src = src;
}
var left = 2; function done() { if (--left === 0) window.finished = true; }
img("http://127.0.0.1:%d/ad.png?x", "adImage", done);
img("http://127.0.0.1:%d/ok.png", "okImage", done);
</script></body></html>""" % (port, port)

rules = [
    {"trigger": {"url-filter": "/ad\\.png", "resource-type": ["image"]}, "action": {"type": "block"}},
    {"trigger": {"url-filter": ".*"}, "action": {"type": "css-display-none", "selector": ".ad-banner"}},
    {"trigger": {"url-filter": ".*", "if-domain": ["*youtube.com"]}, "action": {"type": "css-display-none", "selector": "#nothing"}},
]
# What Kite adds: a script per set of sites that queues its rules, then the
# runtime, both for the sites' URL patterns.
group = ("(window.__kiteShieldsQueue = window.__kiteShieldsQueue || []).push.apply("
         "window.__kiteShieldsQueue, %s);" % json.dumps(
             [["json-prune", "playerResponse.adPlacements"]]))
patterns = ["*://*.youtube.com/*"]

manager = WebKit2.UserContentManager()
def script(source):
    return WebKit2.UserScript.new(source, WebKit2.UserContentInjectedFrames.ALL_FRAMES,
        WebKit2.UserScriptInjectionTime.START, patterns, None)
manager.add_script(script(group))
manager.add_script(script(runtime))

store = WebKit2.UserContentFilterStore.new(tempfile.mkdtemp())
loop = GLib.MainLoop()
compiled = {}
def saved(source, res):
    compiled["filter"] = source.save_finish(res)
    loop.quit()
store.save("test", GLib.Bytes.new(json.dumps(rules).encode()), None, saved)
loop.run()
manager.add_filter(compiled["filter"])

view = WebKit2.WebView.new_with_user_content_manager(manager)
window = Gtk.OffscreenWindow()
window.add(view)
window.show_all()

def js(source, then):
    def finished(v, res):
        then(v.run_javascript_finish(res).get_js_value().to_string())
    view.run_javascript(source, None, finished)

outcome = {}
def poll():
    def got(value):
        if value == "true":
            js("JSON.stringify(Object.assign(results, {"
               "adHidden: getComputedStyle(document.querySelector('.ad-banner')).display === 'none',"
               "contentShown: getComputedStyle(document.querySelector('.content')).display !== 'none'}))",
               lambda v: (outcome.update(json.loads(v)), loop.quit()))
        else:
            GLib.timeout_add(200, poll)
    js("String(!!window.finished)", got)
    return False

# The page's address is youtube.com; its requests go to the local server.
view.load_html(page, "https://www.youtube.com/watch?v=test")
view.connect("load-changed", lambda v, e: e == WebKit2.LoadEvent.FINISHED and GLib.timeout_add(200, poll))
GLib.timeout_add(20000, loop.quit)
loop.run()

expected = {"pruned": True, "videoKept": True, "queueGone": True, "adImage": "blocked",
            "okImage": "loaded", "adHidden": True, "contentShown": True}
failed = 0
for key, want in expected.items():
    got = outcome.get(key)
    ok = got == want
    failed += not ok
    print("%s %s: %s" % ("ok  " if ok else "FAIL", key, got))
sys.exit(1 if failed else 0)
