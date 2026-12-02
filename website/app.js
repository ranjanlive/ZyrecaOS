// ZyrecaOS (os.zyreca.com) interactive UI + live /repo/x86_64/INDEX.txt parser

const TERMINAL_VIEWS = {
  boot: `<span class="t-dim">[stage1]</span> Probing early boot &amp; UEFI/USB storage drivers...
<span class="t-teal">[stage1]</span> Found live SquashFS on /dev/sr0 (iso9660)
<span class="t-teal">[stage1]</span> Switching root (SquashFS + OverlayFS) -&gt; /sbin/init

<span class="t-lime">================================================================</span>
  <span class="t-lime">ZyrecaOS (os.zyreca.com)</span>  |  Kernel 7.3.7-universal (x86_64)
  Firmware: UEFI  |  Coldplug: 35 aliases / 37 modules
  Tools: osctl status | zyreca-wifi | zyreca-power | zyreca-install
<span class="t-lime">================================================================</span>

<span class="t-lime">zyreca:/#</span> osctl status
STATE       NAME        PID     NOTES
<span class="t-teal">running</span>     zram-init   -       256MB zram0 compressed swap active
<span class="t-teal">running</span>     zyreca-net  184     eth0 10.0.2.15/24 (NTP clock synced)
<span class="t-dim">stopped</span>     sshd        -       dropbear 2026.94 (start via osctl)
<span class="t-lime">zyreca:/#</span> _`,

  zpkg: `<span class="t-lime">zyreca:/#</span> cat /etc/zpkg/repo.conf
REPO_URL=https://os.zyreca.com/repo/x86_64

<span class="t-lime">zyreca:/#</span> zpkg update
Syncing package index from https://os.zyreca.com/repo/x86_64 ...
<span class="t-teal">Synced 3 package(s).</span>

<span class="t-lime">zyreca:/#</span> zpkg install htop
Downloading htop-3.5.3-x86_64.zpkg ...
<span class="t-teal">Verified SHA-256 OK.</span>
Installing htop (3.5.3)...
<span class="t-lime">Installed htop (3.5.3).</span>

<span class="t-lime">zyreca:/#</span> htop --version
htop 3.5.3-3.5.3`,

  install: `<span class="t-lime">zyreca:/#</span> zyreca-wifi scan
wlan0: MyStudio-5G (WPA2/WPA3)  -52 dBm

<span class="t-lime">zyreca:/#</span> zyreca-wifi connect "MyStudio-5G" "********"
Saved credentials -&gt; /etc/wpa_supplicant.conf (auto-connects on reboot)
Obtained IP 192.168.1.48 via udhcpc

<span class="t-lime">zyreca:/#</span> zyreca-install /dev/nvme0n1
[1/4] Creating GPT table (1MB BIOS boot + 128MB FAT32 EFI + ext4 Root)
[2/4] Copying kernel, initramfs &amp; SquashFS userland -&gt; ext4 root
[3/4] Installing standalone UEFI (BOOTX64.EFI) + Legacy BIOS bootloader
[4/4] Preserving saved Wi-Fi profile -> target /etc/wpa_supplicant.conf
<span class="t-lime">Install complete. Boot standalone without USB!</span>`
};

// Fallback index matching current repo/x86_64/INDEX.txt when opened over file:// without HTTP server
const FALLBACK_PACKAGES = [
  {
    name: "htop",
    version: "3.5.3",
    bytes: 236876,
    sha256: "04338ad5dcae969d4ab62b23908d58c0a55c5de258049d273227384861aa3c77",
    depends: "",
    desc: "Interactive static system & process monitor",
    filename: "htop-3.5.3-x86_64.zpkg"
  },
  {
    name: "zyreca-tools",
    version: "0.5.1",
    bytes: 69260,
    sha256: "6abae261a10caaa237ecd7ae08cb4cf8faccdbceaa928f128b393426470b1ea5",
    depends: "",
    desc: "ZyrecaOS CLI tools, zyreca-info, zyreca-upgrade, URL-capable signed zpkg & C sudo",
    filename: "zyreca-tools-0.5.1-x86_64.zpkg"
  },
  {
    name: "zyreca-fw-amdgpu",
    version: "2026.12",
    bytes: 14067560,
    sha256: "47869fbc4ee103eab9bcb17780652aab9615825f04c2505278f3ae8b05a7ac96",
    depends: "",
    desc: "AMD Radeon (amdgpu & radeon) GPU firmware blobs",
    filename: "zyreca-fw-amdgpu-2026.12-x86_64.zpkg"
  }
];

let repoPackages = [];

function formatBytes(bytes) {
  const n = Number(bytes) || 0;
  if (n >= 1024 * 1024) return `${(n / (1024 * 1024)).toFixed(2)} MiB`;
  if (n >= 1024) return `${(n / 1024).toFixed(1)} KiB`;
  return `${n} B`;
}

function escapeHtml(str) {
  return String(str)
    .replaceAll("&", "&amp;")
    .replaceAll("<", "&lt;")
    .replaceAll(">", "&gt;")
    .replaceAll('"', "&quot;");
}

function parseIndexText(text) {
  const rows = [];
  for (const rawLine of text.split(/\r?\n/)) {
    const line = rawLine.trim();
    if (!line || line.startsWith("#")) continue;
    const parts = line.split("|");
    if (parts.length < 7) continue;
    rows.push({
      name: parts[0],
      version: parts[1],
      bytes: Number(parts[2]),
      sha256: parts[3],
      depends: parts[4],
      desc: parts[5],
      filename: parts[6],
      url: parts[7] || ""
    });
  }
  return rows;
}

function renderRepoTable(filter = "") {
  const tbody = document.getElementById("repo-tbody");
  const countEl = document.getElementById("repo-count");
  if (!tbody) return;

  const q = filter.trim().toLowerCase();
  const filtered = repoPackages.filter(
    (p) => !q || p.name.toLowerCase().includes(q) || p.desc.toLowerCase().includes(q)
  );

  if (!filtered.length) {
    tbody.innerHTML = `<tr><td colspan="5" style="color:var(--text-muted);text-align:center;padding:1.6rem;">No packages matched "${escapeHtml(filter)}".</td></tr>`;
  } else {
    tbody.innerHTML = filtered
      .map(
        (pkg) => `
      <tr>
        <td>
          <div class="pkg-name">${escapeHtml(pkg.name)}</div>
          <div class="pkg-sha" title="${escapeHtml(pkg.sha256)}">sha256: ${escapeHtml(pkg.sha256.slice(0, 16))}…</div>
        </td>
        <td><span class="pkg-ver">${escapeHtml(pkg.version)}</span></td>
        <td class="mono">${formatBytes(pkg.bytes)}</td>
        <td style="color:var(--text-muted);">${escapeHtml(pkg.desc)}</td>
        <td>
          <div style="display:flex;gap:0.45rem;flex-wrap:wrap;">
            <button type="button" class="copy-btn" data-copy="zpkg install ${escapeHtml(pkg.url || pkg.name)}">Copy install</button>
            <a class="btn btn-ghost btn-sm" href="${escapeHtml(pkg.url || `./repo/x86_64/packages/${encodeURIComponent(pkg.filename)}`)}" download>.zpkg</a>
          </div>
        </td>
      </tr>`
      )
      .join("");
  }

  if (countEl) {
    countEl.textContent = `${filtered.length} of ${repoPackages.length} packages`;
  }
}

async function loadRepoIndex() {
  const statusEl = document.getElementById("repo-status");
  try {
    const res = await fetch("./repo/x86_64/INDEX.txt", { cache: "no-store" });
    if (!res.ok) throw new Error(`HTTP ${res.status}`);
    const parsed = parseIndexText(await res.text());
    if (!parsed.length) throw new Error("Empty index");
    repoPackages = parsed;
    if (statusEl) statusEl.textContent = "Live from ./repo/x86_64/INDEX.txt";
  } catch {
    repoPackages = FALLBACK_PACKAGES;
    if (statusEl) statusEl.textContent = "Synced snapshot (deploy over HTTP for live INDEX.txt)";
  }
  renderRepoTable();
}

document.addEventListener("DOMContentLoaded", () => {
  // Mobile nav toggle
  const menuBtn = document.getElementById("menu-toggle");
  const navLinks = document.getElementById("nav-links");
  if (menuBtn && navLinks) {
    menuBtn.addEventListener("click", () => navLinks.classList.toggle("open"));
    navLinks.querySelectorAll("a").forEach((a) =>
      a.addEventListener("click", () => navLinks.classList.remove("open"))
    );
  }

  // Terminal switcher
  const termBody = document.getElementById("terminal-body");
  const tabs = document.querySelectorAll(".term-tab");
  if (termBody && tabs.length) {
    termBody.innerHTML = TERMINAL_VIEWS.boot;
    tabs.forEach((btn) => {
      btn.addEventListener("click", () => {
        tabs.forEach((b) => b.classList.remove("active"));
        btn.classList.add("active");
        termBody.innerHTML = TERMINAL_VIEWS[btn.dataset.tab] || TERMINAL_VIEWS.boot;
      });
    });
  }

  // Repo search filter
  const searchInput = document.getElementById("repo-filter");
  if (searchInput) {
    searchInput.addEventListener("input", (e) => renderRepoTable(e.target.value));
  }

  // Copy buttons (delegated so dynamically rendered package rows work too)
  document.addEventListener("click", async (e) => {
    const btn = e.target.closest("[data-copy]");
    if (!btn) return;
    const text = btn.getAttribute("data-copy");
    if (!text) return;
    try {
      await navigator.clipboard.writeText(text);
      const prev = btn.textContent;
      btn.textContent = "Copied!";
      setTimeout(() => {
        btn.textContent = prev;
      }, 1300);
    } catch {
      btn.textContent = "Copy failed";
    }
  });

  loadRepoIndex();
});
