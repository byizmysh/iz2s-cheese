# Catalog format

Save the catalog as UTF-8, with one record per line, literal tabs between fields, and a final newline for older readers. Cheese 0.9.1 and later also accept UTF-8 BOM, blank rows, and a final record without a newline. Cheese 0.9.0 reads `IZSTORE1` through `IZSTORE4`. Use `IZSTORE4` for ZIP packages and keep the existing feed URL for older clients. There is no fixed application-count limit.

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

### List a ZIP-only NRO release

Publish a direct NRO whenever the upstream release contains one. For a ZIP-only release, select the Switch 2 NRO inside the archive and use the following records. Replace the sizes and digests with real values. The `file` row describes the expanded NRO. The `zip` row describes the complete download and gives the exact, case-sensitive path to the executable inside it.

```text
IZSTORE4
app	demo	nro-zip	1.0	Demo	Publisher	Tools	A Switch 2 app.
file	<nro-bytes>	<nro-sha256>	launcher.nro
zip	<archive-bytes>	<archive-sha256>	switch/demo/demo.nro
github	https://github.com/OWNER/REPO/releases/download/v1.0/demo.zip
```

In this example, `switch/demo/data/theme.bin` becomes `data/theme.bin` beside the installed executable. Cheese supports stored and deflated entries and verifies the archive, the extracted NRO and the entries’ CRCs. Use relative ASCII paths within the app folder. Dependencies that must be written elsewhere on the SD card require separate installation. For an offline feed, omit the `github` row and put `package.zip` in `/iz2s/iz2s-cheese/payloads/<id>/<nro-sha256>/`.

If enabled catalogs list both forms under the same ID, the direct NRO wins regardless of catalog order. Cheese can offer an update when only the ZIP resources change. Updates and removal preserve user-created files and locally modified resources. An interrupted installation is recovered the next time Cheese opens the app catalog.

The [SD Bench sample catalog](examples/sd-bench/catalog.tsv) uses the official 1.0.0 ZIP. To try it from SD, save the file as `catalog.tsv` in the catalog folder shown in Cheese and enable **Catalogs → SD card**.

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

To update an entry, edit the version, release URL, byte count, and SHA-256 in the same commit. For a local copy of the exact release asset, use `wc -c < app.nro` and `sha256sum app.nro`. New publisher releases become visible after the catalog is updated and users refresh it.

`artwork.bin` is optional. New packs use `IZART2\n` followed by an unsigned 32-bit little-endian image count. Each record contains a 48-byte NUL-padded app ID followed by 96 × 96 RGBA pixels in row order. Use the same IDs as in the TSV. Existing `IZART1\n` packs with their unsigned one-byte image count remain supported. Counts and file lengths are validated before reading images. Thumbnails are loaded on demand into a bounded cache; a larger catalog does not allocate every image in memory.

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

## Cheese updates

Reserve `iz2s-cheese` for IZ2S Cheese itself. Use an official release URL of the form `https://github.com/byizmysh/iz2s-cheese/releases/download/v<VERSION>/iz2s-cheese.iza` or its `.nro` counterpart. An `IZSTORE3` feed can include both groups under this ID. Each current build uses one `file` row and both groups share the `iz2s-cheese` artwork image. Use the actual release sizes and SHA-256 digests, including for same-version rebuilds. Settings can check GitHub Releases directly.

## Dependency limits

Additional IZA `file` records are content-addressed companion assets installed beside `launcher.iza`. Use `nro` for a standalone executable and `nro-zip` for a ZIP-only release with app-local resources. List any external requirements in the description.
