# Kite

Kite is the RenkuOS web browser built on WebKit2, the multi-process WebKit of the Haiku port (UI process, `WebProcess`, `NetworkProcess`). It is a fork of Haiku's WebPositive: it keeps WebPositive's UI and code (tabs, bookmark bar, downloads, URL completion, history) and runs it against the WebKit2 Haiku API, which mirrors the legacy `BWebView`/`BWebPage`/`BWebWindow` API.

Kite is designed for RenkuOS first. It installs next to the legacy WebPositive and never replaces it: it has its own signature (`application/x-vnd.RenkuOS-Kite`), its own settings directory (`~/config/settings/Kite`) and its own Deskbar entry, so both browsers can run at the same time.

It is not a new browser engine or toolkit, and not a port of the WebKit tree: the WebKit work lives in [DruSatori/RenkuWebKit](https://github.com/DruSatori/RenkuWebKit) and ships in the `haikuwebkit2` package, built from the RenkuOSPorts recipe. Kite only consumes that package's headers and libraries.

## Status

Step 1 of the WebKit2 API build-out: WebPositive's sources build unchanged against the WebKit2 API facade of `haikuwebkit2`, and a page loads. Many features behind the facade are still stubs (MHTML save, find, some settings); see the API gap notes for the plan.

The history of this repository is the history of `src/apps/webpositive` and its catalogs in RenkuOS/Source (imported with `git filter-repo` at Source commit `2b9cf5a15e`, whose newest WebPositive change is `16a76a6612`, "WebPositive: add an option to remove finished downloads on exit"). The Kite commits (named NetNegative until the rename) start after that.

## Building

Kite builds with Haiku's makefile-engine. It needs:

- `haiku_devel` and `makefile_engine`.
- `haikuwebkit2` with the step-1 WebKit2 API (the `BWebView`, `BWebPage`, `BWebWindow`, `BWebSettings`, `BWebDownload` facade). The `haikuwebkit2` package currently installed from RenkuOSPorts (REVISION 1) does not have it yet; Kite needs the next `haikuwebkit2` revision. Until that is packaged, point the build at a local WebKit2 build tree (see below).

```
make                          # release build in objects.<arch>-<cc>-release/
make bindcatalogs             # bind the catalogs from locales/ into the binary
make DEBUGGER=TRUE            # debug build
make clean
```

Use `make bindcatalogs` (after `make`) rather than `make catalogs`/`make catalogsinstall`: makefile-engine puts loose catalogs in a directory named after the full signature, `application/x-vnd.RenkuOS-Kite`, which it fails to create and where the Locale Kit would not look (it drops the `application/` supertype).

The WebKit2 location is set with three variables, whose defaults are the layout the `haikuwebkit2` package installs:

| Variable | Default | Meaning |
|---|---|---|
| `WEBKIT2_DIR` | `/boot/system/apps/HaikuWebKit2` | the private WebKit2 prefix |
| `WEBKIT2_HEADERS` | `$(WEBKIT2_DIR)/develop/headers/WebKit2` | WebKit2 API headers |
| `WEBKIT2_LIBDIR` | `$(WEBKIT2_DIR)/lib` | `libWebKit`, `libWebKitLegacy`, `libJavaScriptCore` |

`WEBKIT2_LIBDIR` is also the binary's rpath. The WebKit2 `libJavaScriptCore.so.18` has the same soname as the legacy one in `/boot/system/lib`, so the WebKit2 libraries live in a private directory and Kite finds them only through that rpath. A local build tree with `bin/`, `lib/` and `headers/WebKit2/` is used like this:

```
make WEBKIT2_DIR=/boot/home/nn-test WEBKIT2_HEADERS=/boot/home/nn-test/headers/WebKit2
```

Four Tracker headers that WebPositive needs through `IconMenuItem.h` and `NavMenu.h` (`Model.h`, `IconCache.h`, `Utilities.h`, `SlowMenu.h`) are not in `haiku_devel`; a copy is vendored in `src/tracker-compat/` (see `NOTICE.md`), so no Haiku source tree is needed.

## Running

```
objects.*-release/Kite
```

Kite keeps its settings, bookmarks, history, downloads list, credentials and the WebKit2 cookie store (`cookie.jar.db`, the persistent storage path given to `BWebSettings`) in `~/config/settings/Kite`. The default start page is `data/Welcome.html`, which the package installs as `/boot/system/data/Kite/Welcome.html`. The default bookmarks are WebPositive's (which it gets from the Haiku image) in `data/KiteBookmarks.zip`, a zip with BeOS attributes, which hold the bookmark URLs; the local ones point to `~/config/settings/Kite/LoaderPages`. The package unpacks it to `/boot/system/data/Kite/DefaultSettings`. On the first start, when there is no `~/config/settings/Kite`, Kite copies `~/config/settings/NetNegative` if it exists, and otherwise `DefaultSettings` (found in any data directory, e.g. `~/config/non-packaged/data/Kite/DefaultSettings`), with their attributes. An existing `~/config/settings/Kite` is never changed. For a build that is not installed from the package, unpack the defaults once on Haiku:

```
mkdir -p ~/config/settings/Kite
unzip -o data/KiteBookmarks.zip -d ~/config/settings/Kite
```

## Coexistence with WebPositive

| | WebPositive | Kite |
|---|---|---|
| Signature | `application/x-vnd.Haiku-WebPositive` | `application/x-vnd.RenkuOS-Kite` |
| Settings | `~/config/settings/WebPositive` | `~/config/settings/Kite` |
| Engine | WebKitLegacy (`haikuwebkit`) | WebKit2 (`haikuwebkit2`) |

Kite declares the same file types as WebPositive, so it appears in "Open With", but it does not make itself the preferred application for any type.

## Upstream WebPositive changes

There is no merge relationship with RenkuOS/Source. Later WebPositive changes are ported as patches:

```
git -C <Source> format-patch --stdout <old>..<new> -- src/apps/webpositive | git am -p4 --directory=src
```

## License

The WebPositive sources keep their per-file MIT and BSD notices; new Kite files are MIT. See `LICENSE` and `NOTICE.md`.

## TODO

- The `haikuwebkit2` package should ship its headers in a `haikuwebkit2_devel` package under `develop/headers/WebKit2`.
