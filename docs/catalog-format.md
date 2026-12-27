# Catalog format

Save the catalog as UTF-8, with one record per line, literal tabs between fields, and a final newline for older readers. Cheese 0.9.1 and later also accept UTF-8 BOM, blank rows, and a final record without a newline. Cheese 0.9.0 reads `IZSTORE1` through `IZSTORE4`. Use `IZSTORE4` for ZIP packages. Cheese 0.9.5 reads the same feed and recognizes SD layouts automatically. There is no fixed application-count limit. Online catalog downloads are limited to 8 MiB per TSV and 512 MiB per artwork pack.

With `IZSTORE3`, repeat the `app` group with the same ID once per build: one `iza` and one `nro`. Each build has its own version, `file` rows and `github` URL. Repeating the same ID and kind is invalid. Only one card is displayed. IZ2S prefers IZA for a new installation and keeps an existing NRO selectable for updates and removal. kaiHEN selects NRO and hides IZA-only apps. Artwork remains one image per ID. The old `IZSTORE2` format continues to require unique IDs.

An online catalog can use a different TSV filename. To support Cheese 0.8.0–0.8.1 alongside 0.8.2 and later, publish the IZSTORE2 and IZSTORE3 feeds at separate URLs in the same folder so they can share artwork.

### Move an online catalog

Cheese 0.8.4 and later support a one-line redirect. Publish the new catalog first, then replace the old TSV with the following line. Use a literal tab between the marker and the absolute URL, followed by a newline.

```text
IZREDIRECT1	https://raw.githubusercontent.com/dadadush/switch2-homebrew-catalog/main/catalog/catalog-new2.tsv
```

Cheese checks enabled online catalogs at launch and on refresh. It follows up to four redirects on the same origin and saves the final URL after it downloads and validates the catalog. If the destination fails or the chain loops, Cheese keeps the saved URL and can use the previous cache. Older Cheese versions still need a feed at the old address.

| Record | Fields after the record name |
| --- | --- |
| `app` | ID, `iza` or `nro`, version, title, author, category, description |
| `repository` (optional) | HTTPS project URL |
| `file` | Exact size in bytes, lowercase SHA-256, `launcher.iza` or `launcher.nro` |
| `github` | Direct URL to the launcher in a tagged GitHub Release |

Keep the records for each build together in this order. Different IZA/NRO apps can share an `IZSTORE2` catalog on Cheese 0.8.0+. Two builds of the same app require at least `IZSTORE3` and Cheese 0.8.2+. Cheese 0.9.0 accepts up to 536,870,912 bytes (512 MiB) for each NRO, IZA, IZA companion, ZIP download and individual expanded file. Catalogs for Cheese 0.8.7 and earlier must use files within 128 MiB. Keep the same ID across updates.

Cheese 1.0 accepts **1 to 4,294,967,295 bytes** per package file, ZIP download and individual extracted file. The total extracted size can be larger. ZIP64 offsets are supported within these limits. Cheese checks free space before downloading and again before extracting while the ZIP is still on disk. Allow extra space for temporary files and the existing installation during updates. A single oversize row can prevent older readers from opening the feed. For clients on 0.9.x, keep the shared feed within 512 MiB per file and put larger packages in a separate optional IZSTORE4 feed for 1.0.

The category field contains a single name of up to 23 bytes. In 1.0, the sidebar combines category names across compatible apps from enabled catalogs, ignoring ASCII case. Common names include **Tools**, **Media**, **Emulators**, **Games**, **Ports**, **Social**, **Network** and **System**. Other names are listed alphabetically after these. Avoid the reserved navigation labels **All apps**, **Installed** and **Updates**.

### List a ZIP-only NRO release

Publish a direct NRO whenever the upstream release contains one. For a ZIP-only release, select the Switch 2 NRO inside the archive and use the following records. Replace the sizes and digests with real values. The `file` row describes the expanded NRO. The `zip` row describes the complete download and gives the exact, case-sensitive path to the executable inside it.

```text
IZSTORE4
app	demo	nro-zip	1.0	Demo	Publisher	Tools	A Switch 2 app.
file	<nro-bytes>	<nro-sha256>	launcher.nro
zip	<archive-bytes>	<archive-sha256>	switch/demo/demo.nro
github	https://github.com/OWNER/REPO/releases/download/v1.0/demo.zip
```

In this example, Cheese 0.9.5 installs the resource at `/switch/demo/data/theme.bin`. Cheese supports stored and deflated entries and verifies the archive, the extracted NRO and the entries’ CRCs. Use relative ASCII paths. Cheese 0.9.0 and 0.9.1 can install resources beside the selected executable. Cheese 0.9.5 also recognizes the SD layouts described below. For an offline feed, omit the `github` row and put `package.zip` in `/iz2s/iz2s-cheese/payloads/<id>/<nro-sha256>/`.

If enabled catalogs list both forms under the same ID, the direct NRO wins regardless of catalog order. Cheese can offer an update when only the ZIP resources change. Updates and removal preserve user-created files and locally modified resources. An interrupted installation is recovered the next time Cheese opens the app catalog.

The [SD Bench sample catalog](examples/sd-bench/catalog.tsv) uses the official 1.0.0 ZIP. To try it from SD, save the file as `catalog.tsv` in the catalog folder shown in Cheese and enable **Catalogs → SD card**.

### Automatic ZIP layouts in IZSTORE4

Keep the existing `file`, `zip` and `github` rows. Cheese 0.9.5 uses the exact NRO path from `zip` to locate the SD root. The [sample catalog](examples/sd-layout/catalog.tsv) uses ordinary IZSTORE4 records for all three examples.

| NRO path in the ZIP | What Cheese installs |
| --- | --- |
| `sdcard/switch/demo/demo.nro` | In 1.0, selects the SD subtree directly or inside one release folder, such as `demo-1.2/sdcard/`. Files in a sibling PC folder stay out of the installation. |
| `nx2/switch/sphaira/sphaira.nro` | Selects the `nx2` subtree, strips that prefix and installs `/switch/sphaira/sphaira.nro`. |
| `switch/kodi.nro` | Keeps the flat executable and recognizes `/switch/kodi/` and an adjacent `/switch/data/` folder. |
| `switch/retroarch/retroarch_switch.nro` | Preserves the executable name and installs matching resources under `/retroarch/`. |

In 1.0 the short path starting with `sdcard/switch/` is case-sensitive. An exact match takes priority. If several release folders match, specify the full NRO path. For a full path such as `demo-1.2/sdcard/switch/demo/demo.nro`, Cheese can replace the version suffix of the release folder when selecting another GitHub release. The path inside `sdcard/` stays fixed.

For SD layouts, 1.0 keeps plain-text license files under `licenses/` or `license/` and license, copying or notice files under `assets/`. They go into `notices/` inside the app's receipt directory. Cheese skips preview images in `previews/` and `screenshots/` outside the app directory. These exceptions apply only within the selected SD subtree.

Both editions recognize the app folder and data folders named after the app ID, the first app folder under `switch/` or the NRO filename without its extension. These data folders may be at the SD root or under `switch/`. Loose files beside `switch/`, such as PC setup helpers and instructions, are skipped. Cheese rejects files in unrelated folders, protected paths, links, traversal and conflicting files. Archives without a `switch/` component retain app-local extraction.

Cheese reads older installation receipts. When updating a ZIP installed by an earlier release with the same member path, Cheese keeps the old installation folder if the payload still fits there. A package that needs additional directories can move to its SD layout. User-created files and edited resources remain in their original locations. Cheese can install a new NRO alongside existing resources. If those resources differ from the archive, the installation result reports how many files were kept. The pre-existing files remain on SD after removal, and an existing manually installed launcher still requires manual updates. Older clients can read the same ZIP records but may be unable to install multi-folder archives.

### Custom NRO names

For ZIP releases with a `switch/` path, leave `launcher.nro` in the `file` row. Cheese uses the original name from the archive. For a direct NRO with a required filename, Cheese 0.9.5 also accepts a safe ASCII filename ending in `.nro` in the existing `file` column (up to 79 bytes, no directory separators). For example, `chromium-nx2.nro` under ID `chromium-nx` installs to `/switch/chromium-nx/chromium-nx2.nro`. An explicit name can also override a ZIP filename.

Use the following IZSTORE4 entry for an upstream asset named `chromium-nx2.nro`. Replace `VERSION`, `TAG`, `<bytes>` and `<sha256>` with the actual release details.

```text
IZSTORE4
app	chromium-nx	nro	VERSION	Chromium NX	shodowlo	Tools	Chromium for Switch 2.
repository	https://github.com/shodowlo/chromium-nx
file	<bytes>	<sha256>	chromium-nx2.nro
github	https://github.com/shodowlo/chromium-nx/releases/download/TAG/chromium-nx2.nro
```

**Compatibility.** A custom NRO name requires IZSTORE4 and Cheese 0.9.5 or later. Keep `launcher.nro` in feeds that serve older clients. Cheese itself requires its standard path for self-update.

### List an IZA release

Use an autonomous `.iza` for IZ2S. The catalog ID must match the ID inside the launcher. Publish the launcher and any companions in the same tagged GitHub Release. Use the names from the package’s `sd-bundle.json` for companion files.

Write one `file` row for `launcher.iza`, followed by one `file` row per `asset-<sha256>.izdata` companion. Put the `github` row last and point it to the `.iza` release asset. IZ2S Cheese downloads the companions by their exact names from the same release.

For an IZA with no companion files, the rows look like this. Replace the placeholders with the actual size and SHA-256, and use literal tab separators.

```text
app	my-app	iza	1.0.0	My App	Publisher	Tools	A Switch 2 homebrew app.
file	<bytes>	<sha256>	launcher.iza
github	https://github.com/OWNER/REPO/releases/download/v1.0.0/my-app.iza
```

### Update a catalog entry

To update an entry, edit the version, release URL, byte count, and SHA-256 in the same commit. For a local copy of the exact release asset, use `wc -c < app.nro` and `sha256sum app.nro`. Refresh the catalog to update the app list and the **Updates** tab. Cheese 1.0 can also check the publisher directly during installation or when the user opens **Versions**.

`artwork.bin` is optional. New packs use `IZART2\n` followed by an unsigned 32-bit little-endian image count. Each record contains a 48-byte NUL-padded app ID followed by 96 × 96 RGBA pixels in row order. Use the same IDs as in the TSV. Existing `IZART1\n` packs with their unsigned one-byte image count remain supported. Counts and file lengths are validated before reading images. Thumbnails are loaded on demand into a bounded cache; a larger catalog does not allocate every image in memory.

To extract the embedded icons from NROs, run [build-artwork.py](../tools/build-artwork.py) with Python 3 and Pillow. Use the app IDs from the catalog and pass one `ID=path` argument for each icon.

```sh
python3 tools/build-artwork.py artwork.bin sd-bench=sdbench.nro 'my-app=My App.nro'
```

Add `--legacy` for older clients that require `IZART1`. That format supports at most 255 icons. Publish the resulting `artwork.bin` next to the IZSTORE4 TSV.

<details>
<summary>Offline IZA packages</summary>

For a separate SD-only catalog, use the `IZSTORE1` header and omit the
`repository` and `github` rows. In the `app` row, use `izm` for an IZA
package or `nro` for an NRO. For IZA, list `launcher.iza` first and then
any required `asset-<sha256>.izdata` companions as additional `file` rows.
The IZA package ID must match the catalog ID.

Place the files named by the `file` rows under
`/iz2s/iz2s-cheese/payloads/<id>/<launcher-sha256>/` on microSD.
Use the launcher's SHA-256 as the directory name. IZA packages are
supported by the IZ2S edition of IZ2S Cheese.

</details>

## Version history in IZSTORE4

A single entry with a direct GitHub release URL is enough for Cheese 1.0 to look up other releases. Cheese reads the repository from the `github` row. The optional `repository` row is a link for users. A candidate must have a matching asset name (allowing the version number to change), a valid size and a SHA-256 digest. A different edition or an ambiguous match is skipped. The default install only accepts a newer comparable stable release. If the latest tag has no matching build, Cheese can check up to 20 recent releases for one. An unavailable API leaves the catalog as the fallback. Users can explicitly select older versions and pre-releases.

For a ZIP discovered on GitHub, Cheese checks the publisher's archive digest before extraction, requires the catalog's NRO member path, validates the executable and records its size and SHA-256. For an explicit ZIP catalog entry, both the archive and executable must match the supplied checksums.

To offer older releases offline or cover renamed files, repeat the complete `app` group in IZSTORE4 with the same ID and a different version. Supply the exact file records for each build. Cheese displays one card, prefers the newest comparable version of the same build type and offers the others under **Versions**. A direct NRO still takes priority over a ZIP. Duplicate ID, kind and version combinations are invalid. Reserve one entry per kind for Cheese itself.

Clients before 1.0 reject repeated entries of the same ID and kind. Keep one entry per kind in shared catalogs that serve older clients. GitHub history works with those catalogs without changes.

## Cheese updates

Reserve `iz2s-cheese` for IZ2S Cheese itself. Use an official release URL of the form `https://github.com/byizmysh/iz2s-cheese/releases/download/v<VERSION>/iz2s-cheese.iza` or its `.nro` counterpart. An `IZSTORE3` feed can include both groups under this ID. Each current build uses one `file` row and both groups share the `iz2s-cheese` artwork image. Use the actual release sizes and SHA-256 digests, including for same-version rebuilds. Settings can check GitHub Releases directly.

## Dependency limits

Additional IZA `file` records are content-addressed companion assets installed beside `launcher.iza`. Use `nro` for a standalone executable and `nro-zip` for a ZIP-only release. List any external requirements in the description.
