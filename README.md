# NetNegative

NetNegative is the RenkuOS web browser built on WebKit2, the multi-process WebKit of the Haiku port (UI process, `WebProcess`, `NetworkProcess`). It is a fork of Haiku's WebPositive: it keeps WebPositive's UI and code (tabs, bookmark bar, downloads, URL completion, history) and runs it against the WebKit2 Haiku API, which mirrors the legacy `BWebView`/`BWebPage`/`BWebWindow` API.

NetNegative is designed for RenkuOS first. It installs next to the legacy WebPositive and never replaces it: it has its own signature (`application/x-vnd.RenkuOS-NetNegative`), its own settings directory (`~/config/settings/NetNegative`) and its own Deskbar entry, so both browsers can run at the same time.

It is not a new browser engine or toolkit, and not a port of the WebKit tree: the WebKit changes ship in the `haikuwebkit2` package, built from the RenkuOSPorts recipe and its patchset. NetNegative only consumes that package's headers and libraries.

## Status

Step 1 of the WebKit2 API build-out: WebPositive's sources build unchanged against the WebKit2 API facade of `haikuwebkit2`, and a page loads. Many features behind the facade are still stubs (MHTML save, find, some settings); see the API gap notes for the plan.

The history of this repository is the history of `src/apps/webpositive` and its catalogs in RenkuOS/Source (imported with `git filter-repo` at Source commit `2b9cf5a15e`, whose newest WebPositive change is `16a76a6612`, "WebPositive: add an option to remove finished downloads on exit"). The NetNegative commits start after that.

## Building

NetNegative builds with Haiku's makefile-engine. It needs:

- `haiku_devel` and `makefile_engine`.
- `haikuwebkit2` with the step-1 WebKit2 API (the `BWebView`, `BWebPage`, `BWebWindow`, `BWebSettings`, `BWebDownload` facade). The `haikuwebkit2` package currently installed from RenkuOSPorts (REVISION 1) does not have it yet; NetNegative needs the next `haikuwebkit2` revision. Until that is packaged, point the build at a local WebKit2 build tree (see below).

```
make                          # release build in objects.<arch>-<cc>-release/
make bindcatalogs             # bind the catalogs from locales/ into the binary
make DEBUGGER=TRUE            # debug build
make clean
```

Use `make bindcatalogs` (after `make`) rather than `make catalogs`/`make catalogsinstall`: makefile-engine puts loose catalogs in a directory named after the full signature, `application/x-vnd.RenkuOS-NetNegative`, which it fails to create and where the Locale Kit would not look (it drops the `application/` supertype).

The WebKit2 location is set with three variables, whose defaults are the layout the `haikuwebkit2` package installs:

| Variable | Default | Meaning |
|---|---|---|
| `WEBKIT2_DIR` | `/boot/system/apps/HaikuWebKit2` | the private WebKit2 prefix |
| `WEBKIT2_HEADERS` | `$(WEBKIT2_DIR)/develop/headers/WebKit2` | WebKit2 API headers |
| `WEBKIT2_LIBDIR` | `$(WEBKIT2_DIR)/lib` | `libWebKit`, `libWebKitLegacy`, `libJavaScriptCore` |

`WEBKIT2_LIBDIR` is also the binary's rpath. The WebKit2 `libJavaScriptCore.so.18` has the same soname as the legacy one in `/boot/system/lib`, so the WebKit2 libraries live in a private directory and NetNegative finds them only through that rpath. A local build tree with `bin/`, `lib/` and `headers/WebKit2/` is used like this:

```
make WEBKIT2_DIR=/boot/home/nn-test WEBKIT2_HEADERS=/boot/home/nn-test/headers/WebKit2
```

Four Tracker headers that WebPositive needs through `IconMenuItem.h` and `NavMenu.h` (`Model.h`, `IconCache.h`, `Utilities.h`, `SlowMenu.h`) are not in `haiku_devel`; a copy is vendored in `src/tracker-compat/` (see `NOTICE.md`), so no Haiku source tree is needed.

## Running

```
objects.*-release/NetNegative
```

NetNegative keeps its settings, bookmarks, history, downloads list, credentials and the WebKit2 cookie store (`cookie.jar.db`, the persistent storage path given to `BWebSettings`) in `~/config/settings/NetNegative`. The default start page is `data/Welcome.html`, which the package installs as `/boot/system/data/NetNegative/Welcome.html`. The default bookmarks that WebPositive gets from the Haiku image are in `data/NetNegativeBookmarks.zip` (a zip with BeOS attributes, which hold the bookmark URLs). Until the package installs them, unpack them once on Haiku:

```
mkdir -p ~/config/settings/NetNegative
unzip -o data/NetNegativeBookmarks.zip -d ~/config/settings/NetNegative
```

## Coexistence with WebPositive

| | WebPositive | NetNegative |
|---|---|---|
| Signature | `application/x-vnd.Haiku-WebPositive` | `application/x-vnd.RenkuOS-NetNegative` |
| Settings | `~/config/settings/WebPositive` | `~/config/settings/NetNegative` |
| Engine | WebKitLegacy (`haikuwebkit`) | WebKit2 (`haikuwebkit2`) |

NetNegative declares the same file types as WebPositive, so it appears in "Open With", but it does not make itself the preferred application for any type.

## Upstream WebPositive changes

There is no merge relationship with RenkuOS/Source. Later WebPositive changes are ported as patches:

```
git -C <Source> format-patch --stdout <old>..<new> -- src/apps/webpositive | git am -p4 --directory=src
```

## License

The WebPositive sources keep their per-file MIT and BSD notices; new NetNegative files are MIT. See `LICENSE` and `NOTICE.md`.

## TODO

- Install the default bookmarks with the package and copy them on first run.
- The `haikuwebkit2` package should ship its headers in a `haikuwebkit2_devel` package under `develop/headers/WebKit2`.
