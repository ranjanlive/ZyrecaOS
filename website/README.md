# ZyrecaOS Website & `zpkg` Repository (`os.zyreca.com`)

Static website + deployable `zpkg` package repository directory for **https://os.zyreca.com**.

## Directory Contents
- `index.html`, `styles.css`, `app.js` — Main `os.zyreca.com` website with live `INDEX.txt` parser & package explorer
- `assets/zyreca-os-icon.svg` & `assets/zyreca-os-icon.png` — ZyrecaOS brand icon (paired with `agent.zyreca.com`)
- `repo/x86_64/` — Deployable `zpkg` repository (`INDEX.txt` + `packages/*.zpkg` + `packages/SHA256SUMS.txt`) synced from `..\repo\x86_64\`

## Preview Locally
```bash
python3 -m http.server 8080 --directory /mnt/g/CustomOS-Research/website
```
Then open `http://127.0.0.1:8080/` in your browser (or point ZyrecaOS `ZPKG_REPO=http://10.0.2.2:8080/repo/x86_64 zpkg update`).

## Syncing New Packages Before Deploy
After building new `.zpkg` archives via `scripts/build-zpkg.sh` or `scripts/10-build-zpkg-repo.sh`:
```powershell
Copy-Item G:\CustomOS-Research\repo\x86_64 G:\CustomOS-Research\website\repo\ -Recurse -Force
```
Upload the entire `website\` folder to your web root for `https://os.zyreca.com/`.
