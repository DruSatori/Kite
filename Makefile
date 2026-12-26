## Kite Makefile
##
## Copyright 2026, Dru Satori @ Druware Software Designs.
## All rights reserved. Distributed under the terms of the MIT License.
##
## Builds Kite (WebPositive on the WebKit2 Haiku API) with Haiku's
## makefile-engine:
##	make				builds a release build
##	make DEBUGGER=TRUE	builds with debug information
##	make bindcatalogs	binds the catalogs in locales/ into the application
##				(not "make catalogs": see README)
##	make clean			removes the objects and the application
##	make install		copies Kite to INSTALL_DIR
##
## WEBKIT2_DIR is the private haikuwebkit2 prefix. The defaults are the
## layout the haikuwebkit2 package installs; for a local build tree, e.g.
##	make WEBKIT2_DIR=/boot/home/nn-test \
##		WEBKIT2_HEADERS=/boot/home/nn-test/headers/WebKit2
## The WebKit2 libJavaScriptCore has the same soname as the legacy one in
## /boot/system/lib, so the binary finds the WebKit2 libraries through an
## rpath to WEBKIT2_LIBDIR, and links with -rpath-link so the linker does
## not resolve them against the legacy ones either. WEBKIT2_RPATH is that
## rpath; set it when the libraries are linked from a staging directory but
## will be installed elsewhere.
##
## With the clang-built haikuwebkit2, Kite must be built with clang too: never
## mix GCC- and clang-built WebKit code in one process (see WebKit's
## Tools/haiku/README-clang.md). clang 19 and lld, natively:
##	make CC=clang CXX=clang++
## arm64, cross-compiled on an x86_64 host against an arm64 sysroot:
##	make CC=clang CXX=clang++ SYSROOT=/path/to/arm64-sysroot \
##		WEBKIT2_DIR=/path/to/arm64/HaikuWebKit2 \
##		WEBKIT2_RPATH=/boot/system/apps/HaikuWebKit2/lib
## A plain "make" (GCC) is not affected by any of this.

WEBKIT2_DIR ?= /boot/system/apps/HaikuWebKit2
WEBKIT2_HEADERS ?= $(WEBKIT2_DIR)/develop/headers/WebKit2
WEBKIT2_LIBDIR ?= $(WEBKIT2_DIR)/lib
WEBKIT2_RPATH ?= $(WEBKIT2_LIBDIR)

NAME = Kite
TYPE = APP
APP_MIME_SIG = application/x-vnd.RenkuOS-Kite

SRCS = \
	src/autocompletion/AutoCompleter.cpp \
	src/autocompletion/AutoCompleterDefaultImpl.cpp \
	src/autocompletion/TextViewCompleter.cpp \
	src/support/BaseURL.cpp \
	src/support/FontSelectionView.cpp \
	src/tabview/TabContainerView.cpp \
	src/tabview/TabManager.cpp \
	src/tabview/TabView.cpp \
	src/AuthenticationPanel.cpp \
	src/BookmarkBar.cpp \
	src/BrowserApp.cpp \
	src/BrowserWindow.cpp \
	src/BrowsingHistory.cpp \
	src/CredentialsStorage.cpp \
	src/DownloadProgressView.cpp \
	src/DownloadWindow.cpp \
	src/SettingsKeys.cpp \
	src/SettingsWindow.cpp \
	src/URLInputGroup.cpp \
	src/shields/ShieldsButton.cpp \
	src/shields/ShieldsFilters.cpp \
	src/shields/ShieldsManager.cpp \
	src/shields/ShieldsSettingsView.cpp

RDEFS = Kite.rdef

LIBS = WebKit netservices2 bnetapi columnlistview shared localestub \
	be network tracker translation $(STDCPPLIBS)
LIBPATHS = $(WEBKIT2_LIBDIR)

## src/tracker-compat holds the Tracker headers IconMenuItem.h and NavMenu.h
## need that are not in haiku_devel (see NOTICE.md).
## A cross build takes the headers from the sysroot, not from the host.
ifeq ($(SYSROOT), )
haiku_headers = $(shell findpaths -e B_FIND_PATH_HEADERS_DIRECTORY $(1))
else
haiku_headers = $(SYSROOT)/boot/system/develop/headers/$(1)
endif
SYSTEM_INCLUDE_PATHS = \
	$(WEBKIT2_HEADERS) \
	$(call haiku_headers) \
	$(call haiku_headers,private) \
	$(call haiku_headers,private/interface) \
	$(call haiku_headers,private/netservices2) \
	$(call haiku_headers,private/shared) \
	$(call haiku_headers,private/tracker) \
	src/tracker-compat

LOCAL_INCLUDE_PATHS = src src/autocompletion src/support src/tabview src/shields

LOCALES = be ca cs da de el eo es fi fr fur hr hu id it ja ko lt nb nl pl pt \
	pt_BR ro ru sk sv th tr uk zh_Hans zh_Hant

OPTIMIZE := FULL
WARNINGS = DEFAULT

LINKER_FLAGS = -Wl,-rpath,$(WEBKIT2_RPATH) -Wl,-rpath-link,$(WEBKIT2_LIBDIR)

## clang: the flags the clang haikuwebkit2 is built with, so that wint_t and
## wchar_t mangle as with GCC (libstdc++), and lld with Haiku's segment layout.
ifneq ($(findstring clang, $(CC)), )
CLANG_TARGET ?= aarch64-unknown-haiku
ifneq ($(SYSROOT), )
CLANG_TARGET_FLAGS = --target=$(CLANG_TARGET) --sysroot=$(SYSROOT)
## makefile-engine names the object directory after the host's uname -m.
override MACHINE := $(firstword $(subst -, ,$(CLANG_TARGET)))
endif
COMPILER_FLAGS += $(CLANG_TARGET_FLAGS) -U__WINT_TYPE__
ifneq ($(filter aarch64 arm64, $(or $(MACHINE), $(shell uname -m))), )
COMPILER_FLAGS += -Xclang -fwchar-type=int -Xclang -fsigned-wchar
endif
LINKER_FLAGS += $(CLANG_TARGET_FLAGS) \
	-fuse-ld=lld -Wl,--no-rosegment,-z,norelro,-z,noseparate-code
endif

INSTALL_DIR = $(shell finddir B_USER_NONPACKAGED_DIRECTORY)/apps

## Include the makefile-engine
DEVEL_DIRECTORY := \
	$(shell findpaths -r "makefile_engine" B_FIND_PATH_DEVELOP_DIRECTORY)
include $(DEVEL_DIRECTORY)/etc/makefile-engine
