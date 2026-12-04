# Notices

NetNegative is a fork of WebPositive, the web browser of the Haiku operating system. Most of its code is WebPositive's, with its original copyright and license notices. This file explains where the code comes from and which license applies to what.

## Which license applies

- A file with its own license header is under that license. Keep the header when you change the file, and add your copyright line to it.
- A file without a header that comes from WebPositive (for example `src/support/WindowIcon.h`, the locale catalogs and `data/NetNegativeBookmarks.zip`) is under the MIT License, the license of the Haiku project it comes from.
- A file added by NetNegative (the build files, `README.md`, `tools/`) is under the MIT License in `LICENSE`.

## WebPositive (Haiku)

Source: `src/apps/webpositive` and `data/catalogs/apps/webpositive` of RenkuOS/Source, a fork of Haiku (https://www.haiku-os.org/), imported with `git filter-repo` so the per-file history and authorship are kept. The import was cut at RenkuOS/Source commit `2b9cf5a15e5c60eeabd967225176fb7161c1ffc1`.

The WebPositive sources carry two kinds of notices:

- The MIT License, for most files ("Distributed under the terms of the MIT License"). Copyright holders include Haiku, Inc., Stephan Aßmus, Rene Gollent, Adrien Destugues, Maxime Simon, Michael Lotz, Andrea Anzani, and project beam (Oliver Tappe) for `src/autocompletion/`.
- A BSD two-clause license ("Redistribution and use in source and binary forms ..."), for `src/BrowserApp.cpp`, `src/BrowserApp.h`, `src/BrowserWindow.cpp` and `src/BrowserWindow.h`, from Ryan Leavengood, Andrea Anzani, Maxime Simon, Stephan Aßmus and Michael Lotz. These files ship that notice in source form, and binary distributions must reproduce it in their documentation.

The text of the MIT License as Haiku uses it:

```
Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in
all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
THE SOFTWARE.
```

The application icon in `NetNegative.rdef` is WebPositive's icon from Haiku, kept as a placeholder until NetNegative has its own.

## Tracker headers (Open Tracker License)

`src/tracker-compat/Model.h`, `IconCache.h`, `Utilities.h` and `SlowMenu.h` are unmodified copies of the same files in `src/kits/tracker/` of RenkuOS/Source at commit `2b9cf5a15e5c60eeabd967225176fb7161c1ffc1`. They are needed only to compile against Haiku's private `IconMenuItem.h` and `NavMenu.h`, which include them, and they are not part of `haiku_devel`. They are under the Open Tracker License (Copyright (c) 1991-2000, Be Incorporated), a permissive MIT-style license whose full text is at the top of each file. Tracker(TM), Be(R) and BeOS(R) are trademarks of Be Incorporated.

## WebKit

NetNegative links against the WebKit2 libraries of the `haikuwebkit2` package (WebKit, under the BSD and LGPL licenses of its components). No WebKit code is in this repository.
