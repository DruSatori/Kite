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
## not resolve them against the legacy ones either.

WEBKIT2_DIR ?= /boot/system/apps/HaikuWebKit2
WEBKIT2_HEADERS ?= $(WEBKIT2_DIR)/develop/headers/WebKit2
WEBKIT2_LIBDIR ?= $(WEBKIT2_DIR)/lib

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
SYSTEM_INCLUDE_PATHS = \
	$(WEBKIT2_HEADERS) \
	$(shell findpaths -e B_FIND_PATH_HEADERS_DIRECTORY) \
	$(shell findpaths -e B_FIND_PATH_HEADERS_DIRECTORY private) \
	$(shell findpaths -e B_FIND_PATH_HEADERS_DIRECTORY private/interface) \
	$(shell findpaths -e B_FIND_PATH_HEADERS_DIRECTORY private/netservices2) \
	$(shell findpaths -e B_FIND_PATH_HEADERS_DIRECTORY private/shared) \
	$(shell findpaths -e B_FIND_PATH_HEADERS_DIRECTORY private/tracker) \
	src/tracker-compat

LOCAL_INCLUDE_PATHS = src src/autocompletion src/support src/tabview src/shields

LOCALES = be ca cs da de el eo es fi fr fur hr hu id it ja ko lt nb nl pl pt \
	pt_BR ro ru sk sv th tr uk zh_Hans zh_Hant

OPTIMIZE := FULL
WARNINGS = DEFAULT

LINKER_FLAGS = -Wl,-rpath,$(WEBKIT2_LIBDIR) -Wl,-rpath-link,$(WEBKIT2_LIBDIR)

INSTALL_DIR = $(shell finddir B_USER_NONPACKAGED_DIRECTORY)/apps

## Include the makefile-engine
DEVEL_DIRECTORY := \
	$(shell findpaths -r "makefile_engine" B_FIND_PATH_DEVELOP_DIRECTORY)
include $(DEVEL_DIRECTORY)/etc/makefile-engine
