/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/.
 * SPDX-License-Identifier: MPL-2.0
 * Copyright 2026, Ian Dumych, idumych@gmail.com. */

/*
 * Shields scriptlets: the small page scripts that "+js(...)" filters ask for
 * (example.com##+js(name, args...)). They change what a page's own scripts
 * see before those scripts run; YouTube's ads, for one, come from the same
 * servers as its videos and can only be removed this way, by taking the ad
 * entries out of the player's data.
 *
 * scriptletRuntime is PowerNet's (modules/ShieldsScriptlets.jsm), unchanged:
 * written for Shields from the behaviour uBlock Origin's wiki documents for
 * each scriptlet, not from uBlock Origin's code.
 *
 * Kite adds this file as a user script at document start, after the scripts
 * Shields makes for each set of sites, which queue their rules in
 * window.__kiteShieldsQueue; it runs the queued rules once and removes the
 * queue, before the page's own scripts run.
 */

(function (window) {
"use strict";

// Runs in the page (see the header). rules: [[name, args...], ...].
function scriptletRuntime(window, rules) {
  "use strict";
  const document = window.document;
  const nativeParse = window.JSON.parse;
  const nativeStringify = window.JSON.stringify;
  const hasOwn = Object.prototype.hasOwnProperty;

  function isObjectish(v) {
    return v !== null && (typeof v === "object" || typeof v === "function");
  }

  // --- patterns -------------------------------------------------------------

  // SpiderMonkey 52 has no "s" (dotAll) flag: rewrite "." outside character
  // classes as [\s\S] instead.
  function dotAll(source) {
    let out = "";
    let inClass = false;
    for (let i = 0; i < source.length; i++) {
      let c = source[i];
      if (c === "\\") {
        out += c + (i + 1 < source.length ? source[i + 1] : "");
        i++;
      } else if (inClass) {
        inClass = c !== "]";
        out += c;
      } else if (c === "[") {
        inClass = true;
        out += c;
      } else {
        out += c === "." ? "[\\s\\S]" : c;
      }
    }
    return out;
  }

  // "/source/flags" -> RegExp, null if it isn't one (or can't compile here).
  function regexLiteral(s) {
    let m = /^\/(.+)\/([gimsuy]*)$/.exec(s);
    if (!m) {
      return null;
    }
    let source = m[1];
    let flags = m[2];
    if (flags.indexOf("s") !== -1) {
      source = dotAll(source);
      flags = flags.replace("s", "");
    }
    try {
      return new RegExp(source, flags);
    } catch (e) {
      return false;
    }
  }

  // A string or /regex/ test for text; empty matches everything.
  function makeMatcher(s) {
    if (s === undefined || s === "") {
      return () => true;
    }
    let re = regexLiteral(s);
    if (re === false) {
      return () => false;
    }
    if (re) {
      return text => {
        re.lastIndex = 0;
        return re.test(text);
      };
    }
    return text => text.indexOf(s) !== -1;
  }

  // Trailing "name, value" token pairs, from args[start].
  function tokens(args, start) {
    let out = {};
    for (let i = start; i + 1 < args.length; i += 2) {
      out[args[i]] = args[i + 1];
    }
    return out;
  }

  // "stack" arguments: the call stack must (or with a leading "!", must not)
  // match.
  function stackTest(needle) {
    if (!needle) {
      return () => true;
    }
    let negate = needle[0] === "!";
    let match = makeMatcher(negate ? needle.substring(1) : needle);
    return () => match(new Error().stack || "") !== negate;
  }

  // propsToMatch: space-separated; each is "name:value" (a property of the
  // request: url, method...) or a pattern for the URL. All must match.
  function requestMatcher(props) {
    if (!props || props === "*") {
      return () => true;
    }
    let tests = props.split(/\s+/).filter(Boolean).map(p => {
      let m = /^([A-Za-z]+):(.*)$/.exec(p);
      return m ? { name: m[1], match: makeMatcher(m[2]) }
               : { name: "url", match: makeMatcher(p === "*" ? "" : p) };
    });
    return details => tests.every(t => details[t.name] !== undefined &&
                                       details[t.name] !== null &&
                                       t.match(String(details[t.name])));
  }

  // --- wrapping page functions ----------------------------------------------

  // Replaces owner[prop] with a Proxy, so the function still looks native.
  function wrapMethod(owner, prop, apply) {
    let original = owner && owner[prop];
    if (typeof original !== "function") {
      return false;
    }
    owner[prop] = new Proxy(original, { apply: apply });
    return true;
  }

  // The parts of a fetch() call a propsToMatch can name.
  function fetchDetails(args) {
    let input = args[0];
    let init = args[1];
    let details = {};
    if (typeof input === "string") {
      details.url = input;
    } else if (isObjectish(input)) {
      details.url = typeof input.url === "string" ? input.url : String(input);
      for (let k of ["method", "mode", "credentials", "cache", "redirect",
                     "referrer", "integrity"]) {
        if (typeof input[k] === "string") {
          details[k] = input[k];
        }
      }
    } else {
      details.url = String(input);
    }
    if (isObjectish(init)) {
      for (let k in init) {
        details[k] = init[k];
      }
    }
    if (!details.method) {
      details.method = "GET";
    }
    return details;
  }

  // Wraps fetch() so responses to matching calls go through edit(text),
  // which returns the new text, or null to leave the response alone.
  function editFetchResponses(match, edit) {
    wrapMethod(window, "fetch", (target, self, args) => {
      let promise = Reflect.apply(target, self, args);
      let wanted = false;
      try {
        wanted = match(fetchDetails(args));
      } catch (e) {}
      if (!wanted) {
        return promise;
      }
      return promise.then(response => response.clone().text().then(text => {
        let out = edit(text);
        if (out === null || out === text) {
          return response;
        }
        try {
          let edited = new window.Response(out, {
            status: response.status,
            statusText: response.statusText,
            headers: response.headers,
          });
          Object.defineProperties(edited, {
            url: { value: response.url },
            type: { value: response.type },
            redirected: { value: response.redirected },
          });
          return edited;
        } catch (e) {
          return response;
        }
      }, () => response));
    });
  }

  // The same for XMLHttpRequest: response and responseText of matching
  // requests read edit(text) once they're complete. editObject(value)
  // handles responseType "json", in place.
  function editXhrResponses(match, edit, editObject) {
    let XHR = window.XMLHttpRequest;
    if (!XHR) {
      return;
    }
    let proto = XHR.prototype;
    let requests = new WeakMap();
    wrapMethod(proto, "open", (target, self, args) => {
      try {
        requests.set(self, { method: String(args[0]).toUpperCase(), url: String(args[1]) });
      } catch (e) {}
      return Reflect.apply(target, self, args);
    });
    for (let prop of ["response", "responseText"]) {
      let desc = Object.getOwnPropertyDescriptor(proto, prop);
      if (!desc || !desc.get || !desc.configurable) {
        continue;
      }
      let getter = new Proxy(desc.get, {
        apply(target, self, args) {
          let value = Reflect.apply(target, self, args);
          let info = requests.get(self);
          if (!info || self.readyState !== 4) {
            return value;
          }
          if (info.wanted === undefined) {
            try {
              info.wanted = match(info);
            } catch (e) {
              info.wanted = false;
            }
          }
          if (!info.wanted) {
            return value;
          }
          if (typeof value === "string") {
            if (info.text === undefined) {
              let out = null;
              try {
                out = edit(value);
              } catch (e) {}
              info.text = out === null ? value : out;
            }
            return info.text;
          }
          if (isObjectish(value) && editObject && !info.edited) {
            info.edited = true;
            try {
              editObject(value);
            } catch (e) {}
          }
          return value;
        },
      });
      Object.defineProperty(proto, prop, {
        configurable: true,
        enumerable: desc.enumerable,
        get: getter,
        set: desc.set,
      });
    }
  }

  // --- JSON pruning (json-prune and its fetch/xhr forms) --------------------

  // A property path: dot-separated names; "[]" (each array element), "*"
  // (each own property), "[-]" / "{-}" (remove the array element / property
  // in which the rest of the path is found).
  function parsePath(path) {
    return path.split(".");
  }

  function keysOf(node, token) {
    if (token === "[]" || token === "[-]") {
      if (!Array.isArray(node)) {
        return [];
      }
      let keys = [];
      for (let i = 0; i < node.length; i++) {
        keys.push(i);
      }
      return keys;
    }
    return Object.keys(node);
  }

  function hasPath(node, path, i) {
    if (i >= path.length) {
      return true;
    }
    if (!isObjectish(node)) {
      return false;
    }
    let t = path[i];
    if (t === "[]" || t === "*" || t === "[-]" || t === "{-}") {
      return keysOf(node, t).some(k => hasPath(node[k], path, i + 1));
    }
    return hasOwn.call(node, t) && hasPath(node[t], path, i + 1);
  }

  function pruneAt(node, path, i) {
    if (!isObjectish(node)) {
      return false;
    }
    let t = path[i];
    let last = i === path.length - 1;
    if (t === "[-]") {
      let changed = false;
      if (Array.isArray(node)) {
        for (let k = node.length - 1; k >= 0; k--) {
          if (hasPath(node[k], path, i + 1)) {
            node.splice(k, 1);
            changed = true;
          }
        }
      }
      return changed;
    }
    if (t === "{-}") {
      let changed = false;
      for (let k of Object.keys(node)) {
        if (hasPath(node[k], path, i + 1)) {
          delete node[k];
          changed = true;
        }
      }
      return changed;
    }
    if (t === "[]" || t === "*") {
      let changed = false;
      for (let k of keysOf(node, t)) {
        if (last) {
          delete node[k];
          changed = true;
        } else if (pruneAt(node[k], path, i + 1)) {
          changed = true;
        }
      }
      return changed;
    }
    if (!hasOwn.call(node, t)) {
      return false;
    }
    if (last) {
      delete node[t];
      return true;
    }
    return pruneAt(node[t], path, i + 1);
  }

  // prunePaths / needlePaths are space-separated lists. Returns
  // prune(value) -> whether anything was removed, or null when there is
  // nothing to prune (the log-only form).
  function makePruner(prunePaths, needlePaths) {
    let paths = (prunePaths || "").split(/\s+/).filter(Boolean).map(parsePath);
    if (!paths.length) {
      return null;
    }
    let needles = (needlePaths || "").split(/\s+/).filter(Boolean).map(parsePath);
    return value => {
      if (!isObjectish(value)) {
        return false;
      }
      if (needles.length && !needles.every(n => hasPath(value, n, 0))) {
        return false;
      }
      let changed = false;
      for (let p of paths) {
        if (pruneAt(value, p, 0)) {
          changed = true;
        }
      }
      return changed;
    };
  }

  // Text -> pruned JSON text, or null when it isn't JSON or nothing changed.
  function pruneText(prune, text) {
    let value;
    try {
      value = Reflect.apply(nativeParse, window.JSON, [text]);
    } catch (e) {
      return null;
    }
    return prune(value) ? Reflect.apply(nativeStringify, window.JSON, [value]) : null;
  }

  // Text replacement for the trusted-replace-*-response scriptlets: pattern
  // "*" is the whole text, /regex/ replaces as String.replace does (all
  // matches with "g"), a plain string replaces every occurrence.
  function makeReplacer(pattern, replacement, includes) {
    if (!pattern) {
      return null;
    }
    replacement = replacement || "";
    let mustInclude = includes ? makeMatcher(includes) : null;
    let re = pattern === "*" ? null : regexLiteral(pattern);
    if (re === false) {
      return null;
    }
    return text => {
      if (mustInclude && !mustInclude(text)) {
        return null;
      }
      if (pattern === "*") {
        return replacement;
      }
      if (re) {
        re.lastIndex = 0;
        return text.replace(re, replacement);
      }
      return text.split(pattern).join(replacement);
    };
  }

  // --- set-constant ---------------------------------------------------------

  const NO_VALUE = {};

  function constantValue(raw) {
    switch (raw) {
      case "undefined": return undefined;
      case "false": return false;
      case "true": return true;
      case "null": return null;
      case "''": case "\"\"": case "emptyStr": return "";
      case "[]": case "emptyArr": return new window.Array();
      case "{}": case "emptyObj": return new window.Object();
      case "noopFunc": return function() {};
      case "trueFunc": return function() { return true; };
      case "falseFunc": return function() { return false; };
      case "throwFunc": return function() { throw new window.Error("Shields"); };
    }
    if (/^\d+$/.test(raw) && Number(raw) <= 0x7fff) {
      return Number(raw);
    }
    return NO_VALUE;
  }

  // Calls onLeaf(owner, name) for the last link of a dotted chain from
  // window, now for the objects that exist and later for those the page
  // creates or replaces: each link becomes an accessor that keeps working
  // with any accessor already there (the page's, or another rule's).
  function trapChain(owner, chain, onLeaf) {
    let dot = chain.indexOf(".");
    if (dot === -1) {
      onLeaf(owner, chain);
      return;
    }
    let prop = chain.substring(0, dot);
    let rest = chain.substring(dot + 1);
    let desc;
    let current;
    try {
      desc = Object.getOwnPropertyDescriptor(owner, prop);
      current = owner[prop];
    } catch (e) {
      return;
    }
    if (isObjectish(current)) {
      trapChain(current, rest, onLeaf);
    }
    if (desc && !desc.configurable) {
      return;
    }
    let oldGet = desc && desc.get;
    let oldSet = desc && desc.set;
    let value = current;
    Object.defineProperty(owner, prop, {
      configurable: true,
      enumerable: desc ? desc.enumerable : true,
      get: function() {
        return oldGet ? oldGet.call(this) : value;
      },
      set: function(v) {
        if (oldSet) {
          oldSet.call(this, v);
        } else if (!oldGet) {
          value = v;
        }
        let now = oldGet ? oldGet.call(this) : value;
        if (isObjectish(now)) {
          trapChain(now, rest, onLeaf);
        }
      },
    });
  }

  function setConstant(chain, raw, extra, rest) {
    if (!chain) {
      return;
    }
    let value = constantValue(raw);
    if (value === NO_VALUE) {
      return;
    }
    // A third argument is either the old positional "when" or the start of
    // the tokens.
    let t = extra === "runAt" || extra === "as" || extra === "stack" ?
      tokens([extra].concat(rest), 0) : Object.assign(tokens(rest, 0), { runAt: extra });
    if (t.as === "function" || t.as === "callback") {
      let inner = value;
      value = function() { return inner; };
      if (t.as === "callback") {
        let fn = value;
        value = function() { return fn; };
      }
    } else if (t.as === "resolved") {
      value = window.Promise.resolve(value);
    } else if (t.as === "rejected") {
      value = window.Promise.reject(value);
      value.catch(() => {});
    }
    let fixed = value;
    let defined = v => v !== undefined && v !== null;
    let setLeaf = (owner, prop) => {
      let desc;
      try {
        desc = Object.getOwnPropertyDescriptor(owner, prop);
      } catch (e) {
        return;
      }
      if (desc && !desc.configurable) {
        return;
      }
      let original = desc && !desc.get ? desc.value : undefined;
      if (defined(original) && defined(fixed) && typeof original !== typeof fixed) {
        return;
      }
      // A page write of another type takes over again; others are ignored.
      let taken = false;
      let pageValue;
      Object.defineProperty(owner, prop, {
        configurable: true,
        enumerable: desc ? desc.enumerable : true,
        get: () => taken ? pageValue : fixed,
        set: v => {
          if (taken || (defined(fixed) && defined(v) && typeof v !== typeof fixed)) {
            taken = true;
            pageValue = v;
          }
        },
      });
    };
    let run = () => trapChain(window, chain, setLeaf);
    let when = String(t.runAt || "");
    if (when === "interactive" || when === "end" || when === "2") {
      if (document.readyState === "loading") {
        document.addEventListener("DOMContentLoaded", run, { once: true });
        return;
      }
    } else if (when === "complete" || when === "idle" || when === "3") {
      if (document.readyState !== "complete") {
        window.addEventListener("load", run, { once: true });
        return;
      }
    }
    run();
  }

  // --- the scriptlets -------------------------------------------------------

  const scriptlets = {
    "set-constant": function(chain, value, extra) {
      setConstant(chain, value, extra, Array.prototype.slice.call(arguments, 3));
    },

    "json-prune": function(prunePaths, needlePaths, stack) {
      let prune = makePruner(prunePaths, needlePaths);
      if (!prune) {
        return;
      }
      let stackOk = stackTest(stack);
      wrapMethod(window.JSON, "parse", (target, self, args) => {
        let value = Reflect.apply(target, self, args);
        if (stackOk()) {
          prune(value);
        }
        return value;
      });
      let responseProto = window.Response && window.Response.prototype;
      wrapMethod(responseProto, "json", (target, self, args) => {
        return Reflect.apply(target, self, args).then(value => {
          if (stackOk()) {
            prune(value);
          }
          return value;
        });
      });
    },

    "json-prune-fetch-response": function(prunePaths, needlePaths) {
      let prune = makePruner(prunePaths, needlePaths);
      if (!prune) {
        return;
      }
      let t = tokens(arguments, 2);
      let stackOk = stackTest(t.stackToMatch);
      let match = requestMatcher(t.propsToMatch);
      editFetchResponses(d => match(d) && stackOk(), text => pruneText(prune, text));
    },

    "json-prune-xhr-response": function(prunePaths, needlePaths) {
      let prune = makePruner(prunePaths, needlePaths);
      if (!prune) {
        return;
      }
      let t = tokens(arguments, 2);
      let match = requestMatcher(t.propsToMatch);
      editXhrResponses(match, text => pruneText(prune, text), value => prune(value));
    },

    "trusted-replace-fetch-response": function(pattern, replacement, props) {
      let t = tokens(arguments, 3);
      let replace = makeReplacer(pattern, replacement, t.includes);
      if (replace) {
        editFetchResponses(requestMatcher(props), replace);
      }
    },

    "trusted-replace-xhr-response": function(pattern, replacement, props) {
      let t = tokens(arguments, 3);
      let replace = makeReplacer(pattern, replacement, t.includes);
      if (replace) {
        editXhrResponses(requestMatcher(props), replace, null);
      }
    },

    "remove-node-text": function(nodeName, pattern) {
      if (!nodeName || !pattern) {
        return;
      }
      let t = tokens(arguments, 2);
      let name = nodeName.toLowerCase();
      let match = makeMatcher(pattern);
      let includes = t.includes ? makeMatcher(t.includes) : null;
      let excludes = t.excludes ? makeMatcher(t.excludes) : null;
      let limit = parseInt(t.sedCount, 10) || 0;
      let count = 0;
      let observer = null;
      let handle = node => {
        if (!node || String(node.nodeName).toLowerCase() !== name) {
          return false;
        }
        let text = node.textContent || "";
        if (!text || !match(text) || (includes && !includes(text)) ||
            (excludes && excludes(text))) {
          return false;
        }
        node.textContent = "";
        if (limit && ++count >= limit) {
          stop();
        }
        return true;
      };
      // Gecko tells us about each script just before it runs, text and all.
      let beforeScript = event => {
        if (handle(event.target)) {
          event.preventDefault();
        }
      };
      let stop = () => {
        if (observer) {
          observer.disconnect();
          observer = null;
        }
        document.removeEventListener("beforescriptexecute", beforeScript, true);
      };
      observer = new window.MutationObserver(records => {
        for (let r of records) {
          for (let i = 0; i < r.addedNodes.length; i++) {
            handle(r.addedNodes[i]);
          }
          // Text arriving in an element already there (a script still
          // being parsed).
          if (r.addedNodes.length && r.target !== document) {
            handle(r.target);
          }
        }
      });
      observer.observe(document, { childList: true, subtree: true });
      if (name === "script") {
        document.addEventListener("beforescriptexecute", beforeScript, true);
      }
      if (t.stay) {
        return;
      }
      let quit = () => {
        let after = parseInt(t.quitAfter, 10) || 0;
        if (after > 0) {
          window.setTimeout(stop, after);
        } else {
          stop();
        }
      };
      if (document.readyState === "loading") {
        document.addEventListener("DOMContentLoaded", quit, { once: true });
      } else {
        quit();
      }
    },

    "adjust-setTimeout": function(needle, delay, boost) {
      let match = makeMatcher(needle);
      let wantDelay = delay === "*" ? null : (delay === undefined || delay === "" ? 1000 : parseInt(delay, 10));
      if (wantDelay !== null && isNaN(wantDelay)) {
        return;
      }
      let factor = boost === undefined || boost === "" ? 0.05 : parseFloat(boost);
      if (isNaN(factor)) {
        return;
      }
      factor = Math.min(50, Math.max(0.02, factor));
      wrapMethod(window, "setTimeout", (target, self, args) => {
        let a = Array.prototype.slice.call(args);
        try {
          if ((wantDelay === null || Number(a[1]) === wantDelay) && match(String(a[0]))) {
            a[1] = Number(a[1]) * factor;
          }
        } catch (e) {}
        return Reflect.apply(target, self, a);
      });
    },

    "trusted-prevent-dom-bypass": function(methodPath, targetProp) {
      if (!methodPath) {
        return;
      }
      let parts = methodPath.split(".");
      let owner = window;
      for (let i = 0; i < parts.length - 1 && isObjectish(owner); i++) {
        owner = owner[parts[i]];
      }
      if (!isObjectish(owner)) {
        return;
      }
      let fix = frame => {
        let w;
        try {
          w = frame.contentWindow;
        } catch (e) {
          return;
        }
        if (!w || w === window) {
          return;
        }
        try {
          if (targetProp) {
            w[targetProp] = window[targetProp];
          } else {
            Object.defineProperties(frame, {
              contentWindow: { value: window },
              contentDocument: { value: document },
            });
          }
        } catch (e) {}
      };
      wrapMethod(owner, parts[parts.length - 1], (target, self, args) => {
        let result = Reflect.apply(target, self, args);
        for (let i = 0; i < args.length; i++) {
          let el = args[i];
          if (!isObjectish(el) || el.nodeType !== 1) {
            continue;
          }
          try {
            let tag = String(el.tagName).toUpperCase();
            if (tag === "IFRAME" || tag === "FRAME") {
              fix(el);
            } else if (el.firstElementChild) {
              let frames = el.querySelectorAll("iframe,frame");
              for (let j = 0; j < frames.length; j++) {
                fix(frames[j]);
              }
            }
          } catch (e) {}
        }
        return result;
      });
    },
  };

  for (let rule of rules) {
    let fn = scriptlets[rule[0]];
    if (fn) {
      try {
        fn.apply(null, rule.slice(1));
      } catch (e) {
        // One broken rule must not stop the others.
      }
    }
  }
}

var queue = window.__kiteShieldsQueue;
delete window.__kiteShieldsQueue;
if (!queue || !queue.length) {
  return;
}
// A site and its parent domain may queue the same rule.
var seen = {};
var rules = [];
for (var i = 0; i < queue.length; i++) {
  var key = JSON.stringify(queue[i]);
  if (!seen[key]) {
    seen[key] = true;
    rules.push(queue[i]);
  }
}
scriptletRuntime(window, rules);
})(window);
