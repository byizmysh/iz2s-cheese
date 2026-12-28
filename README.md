# IZ2S Cheese

A free homebrew app store for Nintendo Switch 2. Browse catalogs, queue installs and updates, or roll back to an earlier app version.

**[IZ2S Cheese 1.0](https://github.com/byizmysh/iz2s-cheese/releases/tag/v1.0)** brings faster catalog browsing, a version picker and support for larger ZIP packages.

<p>
  <a href="screenshots/catalog.png"><img src="screenshots/catalog.png" width="49%" alt="Emulators catalog with SW2PS2 selected"></a>
  <a href="screenshots/app-details.png"><img src="screenshots/app-details.png" width="49%" alt="IZtwiNS2 app details in IZ2S Cheese"></a>
</p>

<p align="center">
  ☕ <strong>If you like my work, you can buy me a coffee.</strong> Thank you for your support!
</p>

<p align="center">
  <img src=".github/support.png" width="740" alt="Donation QR codes for USDT (TRC-20), DOGE, ETH and BTC">
</p>

<p align="center">
  <strong>USDT TRC-20:</strong> <code>TXsLnDZqmFHopHpwuuboubTQwfdQDmEyQt</code><br>
  <strong>DOGE:</strong> <code>D7fGmiXNNKNYi9J3aV3tyAfzk78Dz9zGbd</code><br>
  <strong>ETH:</strong> <code>0xaFE5B930ED9C233aBaEeFD7F08b5eD95041D6033</code><br>
  <strong>BTC:</strong> <code>bc1qyrudksxgh7r6va5r26ee9gnpqlemmz06peeq84</code>
</p>

---

## Install IZ2S Cheese

Cheese runs on [IZ2S Platform](https://github.com/byizmysh/IZ2S-Platform) and [kaiHEN](https://github.com/ouncebrew/kaihen). Both downloads contain the same standalone NRO.

> [!IMPORTANT]
> **Restrict the console's internet access before using online homebrew, while keeping local LAN access available for PC Link and FTP.** Configure and verify the restrictions before connecting the console to the internet.
>
> **Recommended on OpenWrt: [SWFence](https://github.com/byizmysh/SWFence).** Keep the console's general internet access blocked, preserve access to your selected local IPv4 network, and add only the GitHub destinations required by IZ2S Cheese as internet exceptions:
>
> ```text
> github.com
> api.github.com
> raw.githubusercontent.com
> release-assets.githubusercontent.com
> objects.githubusercontent.com
> ```
>
> These cover release links and the connection test, raw catalogs and thumbnails, release downloads, and supported download redirects. SWFence uses **exact domain names**: allowing `githubusercontent.com` alone does not allow its subdomains. Follow the SWFence setup and verification instructions; domain exceptions permit resolved destination IPs, which may be shared with other hosts.
>
> **Alternative: [90DNS](https://gitlab.com/a/90dns).** It filters Nintendo domains, but **does not block all internet traffic** and is not a GitHub-only firewall. Follow its console setup and testing instructions, including disabling IPv6 on Switch 2.

Close Cheese before upgrading. Choose one download for your microSD card.

| Download | Installation |
| --- | --- |
| [iz2s-cheese.zip](https://github.com/byizmysh/iz2s-cheese/releases/latest/download/iz2s-cheese.zip) | Extract the archive to the root of the card. It includes the `switch/iz2s-cheese/` folder. |
| [iz2s-cheese.nro](https://github.com/byizmysh/iz2s-cheese/releases/latest/download/iz2s-cheese.nro) | Copy the file to `/switch/iz2s-cheese/iz2s-cheese.nro`. |

You can verify either download against [SHA256SUMS.txt](https://github.com/byizmysh/iz2s-cheese/releases/latest/download/SHA256SUMS.txt).

Open **IZ2S Cheese** from the console's homebrew menu. Upgrades keep your settings and catalogs. By default, Cheese installs apps at `/switch/<id>/<id>.nro`.

Cheese checks its official GitHub release on startup when it runs from the standard SD path. When an update is available, it appears under **Updates**. You can also check from **Settings → Check for Cheese updates**. To upgrade from an earlier build that does not recognize the 1.0 tag, replace the NRO at its existing path once.

Cheese 1.0 reads the same **IZSTORE4** catalogs as 0.9.6. For ZIP releases with a `switch/` folder, Cheese recognizes the SD layout, preserves the NRO filename and installs matching app resources. Older installations keep their folder when the updated package still fits there. See the [ZIP examples](docs/catalog-format.md#automatic-zip-layouts-in-izstore4).

## Browse apps and choose catalogs

On a fresh installation, Cheese automatically loads the Switch 2 Homebrew Catalog at startup. [IZSTORE4 feed](https://raw.githubusercontent.com/dadadush/switch2-homebrew-catalog/main/catalog/catalog-v4.tsv)

Press **+** from any Cheese screen to return to the launcher. If a download is active, jobs are queued or catalog edits are unsaved, press **+** again to confirm or **B** to stay. Exiting clears the queue and discards unapplied catalog edits.

Press **ZR** or tap **Search** to find an app by name, publisher or catalog ID across enabled catalogs. Choose a sidebar category to narrow the results. Press **B** to clear the search and return to the category and app you were browsing. **ZL** switches between the full sidebar and the compact icon view.

The sidebar always shows **All apps**, **Installed** and **Updates**. Below them, Cheese lists categories used by compatible apps in enabled catalogs. Use **L/R** to cycle through every category or tap **More** (•••) to see the next group.

Press **X → Catalogs** from the app list to manage sources. In Catalogs, **X** adds a URL, **A** toggles the selected source, **ZL** enables only that source, and **Y** edits a custom URL. Press **B** to save all changes and reload once. Press **−** or tap **Discard** to restore the previous selection, including after an SD write error. To remove a custom source, press **R** and confirm its name. Cheese saves up to eight URLs, including the community catalog, plus the SD card source.

Pasting the Switch 2 Homebrew Catalog repository URL opens the same feed as **Open community catalog**. Other GitHub repository URLs use `main/catalog/catalog.tsv`. A link to a specific TSV selects that file. When upgrading, Cheese switches the enabled community catalog to IZSTORE4 after the first successful download. If the device is offline, it can still show the previous cache. Other saved catalog addresses and enabled states carry over. A previous SD-only configuration keeps its saved URLs available in the list with their switches off.

Cheese combines enabled sources and reads thumbnails from `artwork.bin` alongside each TSV. Press **Y → Check updates** in the catalog to check for app updates and keep the selected app in focus. If a download is in progress, the check runs after all queued installs finish. Each URL has its own offline cache. Cheese opens cached entries first. After a refresh, you can browse the new list while Cheese loads artwork and verifies installed files in the background. Installation status can change as verification finishes. When two sources list the same build type from the same repository, Cheese prefers the newer numbered version. Open the app and press **Y → Switch source** to choose another listed source for this session.

The NRO release shows one card for each app with a compatible NRO or ZIP build.

For a local catalog, place `catalog.tsv` and `artwork.bin` in `/switch/iz2s-cheese/catalog/`. Enable **SD card** under **Catalogs**. A local catalog already on the card is opened automatically on a clean start.

## Install or switch versions

Open an app and press **A** to install or update it. For GitHub downloads, Cheese checks the publisher's latest stable release when the job starts. It uses a newer numbered release if the asset matches the catalog build and has a published SHA-256 digest. If the publisher's latest release is for a different platform, Cheese checks the first page of recent releases for a compatible build. If the check fails, Cheese uses the catalog version and reports this in **Downloads**. Normal updates never roll back a numbered version.

To choose a specific version, open the app and press **ZR** or tap **Versions**. The list shows the installed version, source, size and release type. Use **Up/Down** to select a row, **L/R** to turn pages and **Load more releases** to fetch older releases. You can also choose **Check versions** on an installed app, even if the catalog shows no update.

Press **A** to review the change and **A** again to confirm, or **B** to cancel. **Roll back** shows the current and target versions. Back up important saves first, as older apps may use different save formats. The queue keeps your selection for this job only. A later normal update uses the latest compatible release again.

Cheese shows versions listed in the catalog and matching assets from the same GitHub repository. Pre-releases from GitHub require manual selection. Missing checksums, different editions or renamed files can limit the list. A ZIP must contain the NRO at the expected path. If GitHub is unavailable, catalog entries remain selectable. The built-in Cheese updater and manual installations use their own update procedures.

**Updates** shows catalog changes for apps installed through Cheese. A changed file with the same version or a tag such as `beta` is marked **Different build**. Review both versions before choosing **Switch build**. **Installed** also lists managed apps whose catalog has been disabled or removed. To **Repair** a missing executable or resource, enable the original catalog.

## Queue downloads

Choose **Install**, **Update**, or **Repair** to start a job. Press **B** to minimize Downloads, then open another app and choose **Add to queue**. Cheese downloads and installs each app in order. Press **B** in the main catalog to open Downloads. During a search, **B** clears the query first. You can also click the right stick (**RS**) in the catalog or on an app's details screen to see the queue without losing your place. In Downloads, select a row and press **X** to remove a waiting job or cancel the current download.

A failed or cancelled job leaves the rest of the queue available. If you close Cheese during an NRO or ZIP install, reopen it with the same catalog enabled. Cheese checks for interrupted file changes before it displays the installed version. It restores the previous files if the install was interrupted before the final commit, or finishes cleanup if the new files were committed. Check the version before retrying. Waiting jobs are kept in memory only.

## Publish your own catalog

Create a separate public GitHub repository. Put `catalog.tsv` and `artwork.bin` at the root of the `main` branch. Open `catalog.tsv`, click **Raw**, and copy the URL into IZ2S Cheese.

See the [catalog format](docs/catalog-format.md) for IZA, NRO and ZIP examples.

## Update IZ2S Cheese

With an online catalog enabled and Cheese installed at its standard path, Cheese checks GitHub in the background after loading the catalog. A dot beside **Updates** indicates available app or Cheese updates. Installation requires confirmation.

Choose **Check for update** on the IZ2S Cheese app card or open **Settings → Check for Cheese updates**. Cheese checks the latest stable release on GitHub and downloads its NRO. It verifies GitHub's published SHA-256 digest and keeps a copy of the previous executable. Reopen Cheese after updating. This check uses `api.github.com`. Your saved catalog addresses and caches carry over.

If you are switching from the IZA edition, install the NRO manually once. Copy your local catalog files to the NRO catalog folder if you use the SD card source.

## Executables and dependencies

- **Cheese NRO.** The `.nro` contains the program, fonts and icons.
- **Cheese IZA.** The `.iza` contains the executable, launcher metadata, shaders, fonts and icons. This edition can be built from source for IZ2S Platform.
- **Other apps** may require game data, BIOS or firmware supplied by the user. Cheese prefers a standalone NRO. For ZIP-only releases, compatible catalogs can install the NRO and its resources together. Cheese 1.0 accepts up to 4 GiB minus one byte per download and per extracted file. Leave space for both the ZIP and its extracted contents. [Catalog format](docs/catalog-format.md#list-a-zip-only-nro-release)

Both editions contain their own application code. IZA uses SDK services for networking, TLS, the system keyboard and threads. Catalogs and artwork are published separately.

See [building and native modules](docs/building.md) for SDK requirements and checks.

## Licenses

<details>
<summary>IZ2S Cheese (MIT)</summary>

```text
MIT License

Copyright (c) 2026 IZMYSH contributors

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```

</details>

<details>
<summary>DejaVu fonts</summary>

```text
Fonts are (c) Bitstream (see below). DejaVu changes are in public domain.
Glyphs imported from Arev fonts are (c) Tavmjong Bah (see below)


Bitstream Vera Fonts Copyright
------------------------------

Copyright (c) 2003 by Bitstream, Inc. All Rights Reserved. Bitstream Vera is
a trademark of Bitstream, Inc.

Permission is hereby granted, free of charge, to any person obtaining a copy
of the fonts accompanying this license ("Fonts") and associated
documentation files (the "Font Software"), to reproduce and distribute the
Font Software, including without limitation the rights to use, copy, merge,
publish, distribute, and/or sell copies of the Font Software, and to permit
persons to whom the Font Software is furnished to do so, subject to the
following conditions:

The above copyright and trademark notices and this permission notice shall
be included in all copies of one or more of the Font Software typefaces.

The Font Software may be modified, altered, or added to, and in particular
the designs of glyphs or characters in the Fonts may be modified and
additional glyphs or characters may be added to the Fonts, only if the fonts
are renamed to names not containing either the words "Bitstream" or the word
"Vera".

This License becomes null and void to the extent applicable to Fonts or Font
Software that has been modified and is distributed under the "Bitstream
Vera" names.

The Font Software may be sold as part of a larger software package but no
copy of one or more of the Font Software typefaces may be sold by itself.

THE FONT SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS
OR IMPLIED, INCLUDING BUT NOT LIMITED TO ANY WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT OF COPYRIGHT, PATENT,
TRADEMARK, OR OTHER RIGHT. IN NO EVENT SHALL BITSTREAM OR THE GNOME
FOUNDATION BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, INCLUDING
ANY GENERAL, SPECIAL, INDIRECT, INCIDENTAL, OR CONSEQUENTIAL DAMAGES,
WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF
THE USE OR INABILITY TO USE THE FONT SOFTWARE OR FROM OTHER DEALINGS IN THE
FONT SOFTWARE.

Except as contained in this notice, the names of Gnome, the Gnome
Foundation, and Bitstream Inc., shall not be used in advertising or
otherwise to promote the sale, use or other dealings in this Font Software
without prior written authorization from the Gnome Foundation or Bitstream
Inc., respectively. For further information, contact: fonts at gnome dot
org.

Arev Fonts Copyright
------------------------------

Copyright (c) 2006 by Tavmjong Bah. All Rights Reserved.

Permission is hereby granted, free of charge, to any person obtaining
a copy of the fonts accompanying this license ("Fonts") and
associated documentation files (the "Font Software"), to reproduce
and distribute the modifications to the Bitstream Vera Font Software,
including without limitation the rights to use, copy, merge, publish,
distribute, and/or sell copies of the Font Software, and to permit
persons to whom the Font Software is furnished to do so, subject to
the following conditions:

The above copyright and trademark notices and this permission notice
shall be included in all copies of one or more of the Font Software
typefaces.

The Font Software may be modified, altered, or added to, and in
particular the designs of glyphs or characters in the Fonts may be
modified and additional glyphs or characters may be added to the
Fonts, only if the fonts are renamed to names not containing either
the words "Tavmjong Bah" or the word "Arev".

This License becomes null and void to the extent applicable to Fonts
or Font Software that has been modified and is distributed under the
"Tavmjong Bah Arev" names.

The Font Software may be sold as part of a larger software package but
no copy of one or more of the Font Software typefaces may be sold by
itself.

THE FONT SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND,
EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO ANY WARRANTIES OF
MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT
OF COPYRIGHT, PATENT, TRADEMARK, OR OTHER RIGHT. IN NO EVENT SHALL
TAVMJONG BAH BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY,
INCLUDING ANY GENERAL, SPECIAL, INDIRECT, INCIDENTAL, OR CONSEQUENTIAL
DAMAGES, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
FROM, OUT OF THE USE OR INABILITY TO USE THE FONT SOFTWARE OR FROM
OTHER DEALINGS IN THE FONT SOFTWARE.

Except as contained in this notice, the name of Tavmjong Bah shall not
be used in advertising or otherwise to promote the sale, use or other
dealings in this Font Software without prior written authorization
from Tavmjong Bah. For further information, contact: tavmjong @ free
. fr.

TeX Gyre DJV Math
-----------------
Fonts are (c) Bitstream (see below). DejaVu changes are in public domain.

Math extensions done by B. Jackowski, P. Strzelczyk and P. Pianowski
(on behalf of TeX users groups) are in public domain.

Letters imported from Euler Fraktur from AMSfonts are (c) American
Mathematical Society (see below).
Bitstream Vera Fonts Copyright
Copyright (c) 2003 by Bitstream, Inc. All Rights Reserved. Bitstream Vera
is a trademark of Bitstream, Inc.

Permission is hereby granted, free of charge, to any person obtaining a copy
of the fonts accompanying this license (“Fonts”) and associated
documentation
files (the “Font Software”), to reproduce and distribute the Font Software,
including without limitation the rights to use, copy, merge, publish,
distribute,
and/or sell copies of the Font Software, and to permit persons  to whom
the Font Software is furnished to do so, subject to the following
conditions:

The above copyright and trademark notices and this permission notice
shall be
included in all copies of one or more of the Font Software typefaces.

The Font Software may be modified, altered, or added to, and in particular
the designs of glyphs or characters in the Fonts may be modified and
additional
glyphs or characters may be added to the Fonts, only if the fonts are
renamed
to names not containing either the words “Bitstream” or the word “Vera”.

This License becomes null and void to the extent applicable to Fonts or
Font Software
that has been modified and is distributed under the “Bitstream Vera”
names.

The Font Software may be sold as part of a larger software package but
no copy
of one or more of the Font Software typefaces may be sold by itself.

THE FONT SOFTWARE IS PROVIDED “AS IS”, WITHOUT WARRANTY OF ANY KIND, EXPRESS
OR IMPLIED, INCLUDING BUT NOT LIMITED TO ANY WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT OF COPYRIGHT, PATENT,
TRADEMARK, OR OTHER RIGHT. IN NO EVENT SHALL BITSTREAM OR THE GNOME
FOUNDATION
BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, INCLUDING ANY GENERAL,
SPECIAL, INDIRECT, INCIDENTAL, OR CONSEQUENTIAL DAMAGES, WHETHER IN AN
ACTION
OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF THE USE OR
INABILITY TO USE
THE FONT SOFTWARE OR FROM OTHER DEALINGS IN THE FONT SOFTWARE.
Except as contained in this notice, the names of GNOME, the GNOME
Foundation,
and Bitstream Inc., shall not be used in advertising or otherwise to promote
the sale, use or other dealings in this Font Software without prior written
authorization from the GNOME Foundation or Bitstream Inc., respectively.
For further information, contact: fonts at gnome dot org.

AMSFonts (v. 2.2) copyright

The PostScript Type 1 implementation of the AMSFonts produced by and
previously distributed by Blue Sky Research and Y&Y, Inc. are now freely
available for general use. This has been accomplished through the
cooperation
of a consortium of scientific publishers with Blue Sky Research and Y&Y.
Members of this consortium include:

Elsevier Science IBM Corporation Society for Industrial and Applied
Mathematics (SIAM) Springer-Verlag American Mathematical Society (AMS)

In order to assure the authenticity of these fonts, copyright will be
held by
the American Mathematical Society. This is not meant to restrict in any way
the legitimate use of the fonts, such as (but not limited to) electronic
distribution of documents containing these fonts, inclusion of these fonts
into other public domain or commercial font collections or computer
applications, use of the outline data to create derivative fonts and/or
faces, etc. However, the AMS does require that the AMS copyright notice be
removed from any derivative versions of the fonts which have been altered in
any way. In addition, to ensure the fidelity of TeX documents using Computer
Modern fonts, Professor Donald Knuth, creator of the Computer Modern faces,
has requested that any alterations which yield different font metrics be
given a different name.

$Id$
```

</details>

<details>
<summary>GitHub Octicons (MIT)</summary>

```text
MIT License

Copyright (c) 2026 GitHub Inc.

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```

</details>

<details>
<summary>stb_image (MIT)</summary>

```text
Copyright (c) 2017 Sean Barrett
Permission is hereby granted, free of charge, to any person obtaining a copy of
this software and associated documentation files (the "Software"), to deal in
the Software without restriction, including without limitation the rights to
use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies
of the Software, and to permit persons to whom the Software is furnished to do
so, subject to the following conditions:
The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.
THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```

</details>

<details>
<summary>libounce (ISC)</summary>

```text
Copyright (c) 2026 libounce contributors

Permission to use, copy, modify, and/or distribute this software for any
purpose with or without fee is hereby granted, provided that the above
copyright notice and this permission notice appear in all copies.

THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES
WITH REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF
MERCHANTABILITY AND FITNESS. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR
ANY SPECIAL, DIRECT, INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES
WHATSOEVER RESULTING FROM LOSS OF USE, DATA OR PROFITS, WHETHER IN AN
ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING OUT OF
OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE.
```

</details>

<details>
<summary>libnx (ISC)</summary>

```text
Copyright 2017-2018 libnx Authors

Permission to use, copy, modify, and/or distribute this software for any purpose with or without fee is hereby granted, provided that the above copyright notice and this permission notice appear in all copies.

THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES WITH REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR ANY SPECIAL, DIRECT, INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES WHATSOEVER RESULTING FROM LOSS OF USE, DATA OR PROFITS, WHETHER IN AN ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING OUT OF OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE.
```

</details>

<details>
<summary>mimalloc (MIT)</summary>

```text
MIT License

Copyright (c) 2018-2025 Microsoft Corporation, Daan Leijen

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```

</details>

<details>
<summary>miniz 3.1.2 (ZIP reader)</summary>

```text
Copyright 2013-2014 RAD Game Tools and Valve Software
Copyright 2010-2014 Rich Geldreich and Tenacious Software LLC
Copyright 2016 Martin Raiber
All Rights Reserved.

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

This is free and unencumbered software released into the public domain.

Anyone is free to copy, modify, publish, use, compile, sell, or
distribute this software, either in source code form or as a compiled
binary, for any purpose, commercial or non-commercial, and by any
means.

In jurisdictions that recognize copyright laws, the author or authors
of this software dedicate any and all copyright interest in the
software to the public domain. We make this dedication for the benefit
of the public at large and to the detriment of our heirs and
successors. We intend this dedication to be an overt act of
relinquishment in perpetuity of all present and future rights to this
software under copyright law.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND,
EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF
MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.
IN NO EVENT SHALL THE AUTHORS BE LIABLE FOR ANY CLAIM, DAMAGES OR
OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE,
ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR
OTHER DEALINGS IN THE SOFTWARE.

For more information, please refer to <http://unlicense.org/>
```

</details>
