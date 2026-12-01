# ZyrecaOS `zpkg` Package Manager Guide (`os.zyreca.com`)

`zpkg` is ZyrecaOS's lightweight, zero-bloat package manager written in POSIX shell (`src/tools/zpkg`) and powered by BusyBox `1.38.0` (`unxz`, `tar`, `sha256sum`, `awk`) and `curl 8.23.0` (OpenSSL `3.6.5` HTTPS).

Default repository URL (configured in `/etc/zpkg/repo.conf`):

```text
REPO_URL=https://os.zyreca.com/repo/x86_64
```

You can override it temporarily via `ZPKG_REPO=<url> zpkg ...` or `zpkg --repo <url> <command>`.

---

## 1. User Commands (Inside ZyrecaOS)

Make sure networking is up (`zyreca-net` or `zyreca-wifi connect <SSID> <PASS>`) before fetching remote packages:

```sh
zpkg update                  # Download INDEX.txt from REPO_URL to /var/lib/zpkg/index.txt
zpkg search [keyword]        # Search repository packages (or list all if omitted)
zpkg info <pkg>              # Show installed + repository metadata (version, size, sha256, deps)
zpkg install <pkg|file.zpkg> # Resolve dependencies, verify SHA-256, extract .tar.xz to /
zpkg list                    # List packages currently installed via zpkg
zpkg upgrade                 # Sync index and upgrade any outdated installed packages
zpkg remove <pkg>            # Remove tracked files listed in /var/lib/zpkg/installed/<pkg>.files
zpkg clean                   # Clear downloaded .zpkg archives from /var/cache/zpkg
```

### Runtime State Layout
- `/etc/zpkg/repo.conf` — Default repository URL (`REPO_URL=...`)
- `/var/lib/zpkg/index.txt` — Cached repository index (`INDEX.txt`)
- `/var/lib/zpkg/installed/<pkg>.info` — Installed package metadata (`name`, `version`, `depends`, `desc`)
- `/var/lib/zpkg/installed/<pkg>.files` — Installed file manifest used by `zpkg remove`
- `/var/cache/zpkg/` — Downloaded `.zpkg` archive cache

---

## 2. `.zpkg` Archive & `INDEX.txt` Specification

A `.zpkg` package is a plain `tar.xz` archive (`.tar.xz` chosen because BusyBox `1.38.0` includes `unxz` + `tar` natively without `zstd` bloat) containing:
- `PKGINFO` at archive root:
  ```ini
  name=htop
  version=3.5.3
  arch=x86_64
  depends=
  desc=Interactive static system & process monitor
  ```
- Filesystem payload relative to `/` (e.g., `usr/bin/htop`, `lib/firmware/amdgpu/...`).

Note: Because BusyBox `tar` does not support the `-p` flag, `zpkg` extracts payloads using `unxz -dc "$pkgfile" | tar -xf - -C /` after verifying the downloaded file's `sha256sum` against `INDEX.txt`.

### `INDEX.txt` Schema
Pipe-delimited (`|`) lines (`#` lines are comments):

```text
# ZyrecaOS x86_64 Package Index (os.zyreca.com)
# Format: name|version|bytes|sha256|depends|desc|filename
```

Dependencies in `depends` are comma-separated (`dep1,dep2`) and resolved recursively up to depth `12`.

---

## 3. Building & Publishing Packages (`scripts/`)

### Package Builder (`scripts/build-zpkg.sh`)
Packages any staging root directory into `<repo_dir>/packages/<name>-<version>-x86_64.zpkg`, injects `PKGINFO`, updates `<repo_dir>/INDEX.txt`, and regenerates `<repo_dir>/packages/SHA256SUMS.txt`:

```bash
bash /mnt/g/CustomOS-Research/scripts/build-zpkg.sh \
  <name> <version> <stage_dir> "<description>" "[depends]" "[repo_dir]"
```

- Default `repo_dir`: `/mnt/g/CustomOS-Research/repo/x86_64`

### Starter Repository Pipeline (`scripts/10-build-zpkg-repo.sh`)
Builds the initial `x86_64` repository in `repo/x86_64/`:
1. **`htop-3.5.3-x86_64.zpkg`** — Fetches `htop-3.5.3.tar.xz` into `source/tools/`, compiles statically with `musl-gcc` + `libncursesw.a` (`--enable-unicode`), copies binary to `artifacts/x86_64/zyreca-userland/htop`, and packages `/usr/bin/htop`.
2. **`zyreca-tools-0.4.1-x86_64.zpkg`** — Over-the-air update bundle for `zpkg`, `zyreca-wifi`, `zyreca-part`, `zyreca-install`, `zyreca-power`, `zyreca-net`, and `osctl`.
3. **`zyreca-fw-amdgpu-2026.12-x86_64.zpkg`** — Optional upstream AMD Radeon (`amdgpu` + `radeon`) firmware blobs kept out of the Live ISO to preserve small ISO size while enabling on-demand install via `zpkg install zyreca-fw-amdgpu`.

---

## 4. Hosting on `https://os.zyreca.com/repo/x86_64` or Testing on LAN

### Static Web Host (`os.zyreca.com`)
Upload the contents of `G:\CustomOS-Research\repo\` directly to your HTTPS web root so these paths resolve cleanly:
- `https://os.zyreca.com/repo/x86_64/INDEX.txt`
- `https://os.zyreca.com/repo/x86_64/packages/<name>-<version>-x86_64.zpkg`
- `https://os.zyreca.com/repo/x86_64/packages/SHA256SUMS.txt`

### Local HTTP Test Server (LAN / QEMU)
Serve `repo\` locally with Python and point `zpkg` at your host IP (or `10.0.2.2` inside QEMU `-netdev user`):

```bash
python3 -m http.server 18080 --directory /mnt/g/CustomOS-Research/repo
```

Inside ZyrecaOS (QEMU):
```sh
export ZPKG_REPO=http://10.0.2.2:18080/x86_64
zpkg update
zpkg search
zpkg install htop
```
