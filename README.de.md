# Schedule I — Android-Port (`arm64-v8a`)

**[English (README.md)](README.md)**

Ein **Bring Your Own Game (BYOG)** Clean-Room Android-Port (`arm64-v8a`) für **Schedule I** (Unity `2022.3.62f2` IL2CPP, TVGS) mit nativem Android-Vulkan-Renderer, integriertem **Cranelift ARM64 Lazy JIT** und persistentem Festplattencache.

> **Rechtlicher Hinweis / Clean-Room:** Dieses Repository enthält **keinerlei** urheberrechtlich geschützte Spieldateien, Spielcode-Lifts oder proprietäre Unity-Editor-Binärdateien. Du benötigst deine eigene legal erworbene PC-Version von Schedule I (sowie für eigene Builds die Unity-`2022.3.62f2`-Android-Laufzeit).

---

## Verifizierte Screenshots auf Hardware (AYN Odin 3 · Vulkan)

| Hauptmenü | Hyland Point | Autohaus (Dealership) |
| :---: | :---: | :---: |
| ![Hauptmenü](docs/shot_odin3_menu.jpg) | ![Hyland Point](docs/shot_odin3_hyland.jpg) | ![Autohaus](docs/shot_odin3_dealership.jpg) |

---

## Highlights

- **Clean-Room On-Device Cranelift ARM64 Lazy JIT (`jit/` -> `libs1jit.a`)**:
  - Übersetzt Win64-x86-64-Funktionen aus `GameAssembly.dll` direkt auf dem Gerät bei Bedarf in nativen ARM64-Maschinencode (`iced-x86` + `cranelift-codegen`, W^X-geschützte Arena).
  - **Keine hartkodierten Spiel-RVAs** — bindet PE-IAT-Importe dynamisch (inkl. `WS2_32.dll`-Ordinals), löst alle 241 Unity-2022.3-`il2cpp_*`-Exporte dynamisch auf und erkennt MSVC-`.pdata`-Exception-Handler (FH4/FH3/SEH/GS) automatisch strukturell.
  - **ASLR-sicherer persistenter Festplattencache** (`jit_cache/s1jit-v1-<arch>-<sha16>.bin`) mit Bulk-Slab-Laden für extrem schnelle Folgestarts ohne erneute Kompilierung.
  - **Eine kompakte Clean-Room-APK** statt ~1,2 GB gesplitteter statischer AOT-APKs.
- **Natives Unity 2022.3.62f2 Vulkan-Rendering (`-force-vulkan`)**:
  - Nutzt die echte Android-`libunity.so` im Vulkan-Modus mit unserer eigenen `libil2cpp.so`-Kompatibilitätsschicht.
  - PC-seitiger Single-OBB- & DXBC-zu-SPIR-V-Shader-Repacker (`tools/build_android_obb.py`, `tools/s1_repack_vulkan_assets.py`).
- **Zweisprachiger Android-Launcher (Deutsch & Englisch)**:
  - Folgt automatisch der Android-Systemsprache (`android/res/values/strings.xml` + `android/res/values-de/strings.xml`).
  - Integrierter SAF-Importer für `main.1.com.schedule1.recomp.obb` (mit Fortschrittsbalken & MB/s) sowie Fallback-Ordner-Import (`GameAssembly.dll` + `global-metadata.dat`).
  - Live-Anzeige der JIT-Cache-Größe, **JIT-Cache leeren**, **ARM64 Lazy-JIT-Selbsttest** und direkte Android-Gamepad-zu-XInput-Bridge.
- **16-KB-Seitenausrichtung**: ELF `PT_LOAD` (`0x4000`) und APK für Android 15+ ausgerichtet.

---

## Schnellstart (Endanwender — ohne PC-Skripte!)

1. **APK herunterladen & installieren:** `Schedule1-Android-Lazy-0.4.0.apk` aus den [Releases](https://github.com/zwaetschge/schedule-1-android/releases) auf einem `arm64-v8a`-Gerät ab Android 10 (API 29+) mit Vulkan installieren.
2. **Eigenen Steam-Ordner `Schedule I` kopieren** (oder als `.zip` packen) und aufs Smartphone/Handheld übertragen.
3. **Schedule I Launcher öffnen**:
   - **Steam-Spieleordner öffnen („Schedule I“)** antippen und deinen Steam-Ordner wählen, **ODER**
   - **Steam-ZIP oder OBB öffnen (.zip / .obb)** antippen und dein `.zip`-Archiv (oder eine fertige OBB) auswählen.
   - Der eingebaute native ARM64-Konverter (`libs1repack.so`) kompiliert alle 26.989 DXBC-Shader direkt auf dem Gerät zu Vulkan SPIR-V/SMOL-V, wendet die Android/URP-Patches an und erstellt automatisch `main.1.com.schedule1.recomp.obb`!
4. *(Optional)* **ARM64 Lazy-JIT-Selbsttest starten** zum Prüfen von `DllMain` + `il2cpp_init` und Vorwärmen des JIT-Caches.
5. **Schedule I starten (Vulkan)** antippen.

## Multiplayer (LAN & eigener Relay-Server)

- **Gleiches WLAN / LAN (Zero-Config):**
  1. **Verbindungsmodus** auf **LAN (Gleiches WLAN)** lassen und pro Gerät einen Spielernamen wählen.
  2. **Host:** Spiel starten und wie gewohnt eine Multiplayer-Lobby öffnen — das Gerät startet automatisch einen lokalen Hub (`:27060`) und sendet LAN-Beacons (`:27061`).
  3. **Mitspieler:** Im Launcher **LAN- / Server-Lobbies suchen** tippen und direkt auf die gefundene Lobby tippen (oder die angezeigte LAN-IP des Hosts eingeben und **Direkt per IP:Port beitreten & starten** wählen).
- **Internet / eigene Server-Instanz (wie Skyrim-Server):**
  1. Den abhängigkeitsfreien Relay-Server auf deinem Server/VPS/NAS starten (siehe [server/README.md](server/README.md)):
     ```bash
     python3 server/s1_relay_server.py --host 0.0.0.0 --port 27060
     ```
  2. Im Launcher **Eigener Relay-Server** auswählen, `dein-server:27060` eintragen — Host startet die Lobby, Freunde treten per **LAN- / Server-Lobbies suchen** bei.

---

## Selbst bauen

### 1. Unity `2022.3.62f2` Android IL2CPP-Laufzeit bereitstellen
Unity `2022.3.62f2` mit **Android Build Support** über Unity Hub installieren und einmalig bereitstellen (bleibt über `.gitignore` außerhalb von Git):

```bash
UNITY_ANDROID_DIR="/pfad/zu/Unity/Hub/Editor/2022.3.62f2/Editor/Data" \
  ./tools/fetch_unity_android.sh
```

### 2. Clean-Room ARM64 Lazy-JIT-APK bauen (ohne PC-Spieldateien beim Build)

```bash
# Direkt lokal (mit Rust aarch64-linux-android, Android NDK r27+, SDK 35, JDK 17):
./build.sh --lazy

# Oder reproduzierbar im Docker-Container (Linux / Windows WSL2):
docker build -t schedule1-build -f docker/Dockerfile .
docker run --rm -v "$PWD:/w" -w /w schedule1-build bash /w/build.sh --lazy
```

Ergebnis: `out/Schedule1-Android-Lazy-<version>.apk` (100 % Clean-Room, signiert & 16-KB-ausgerichtet).

### 3. Self-Build ARM64 AOT-APK bauen (mit automatischem Lazy-JIT-Fallback)

Für sofortigen Start ohne JIT-Warmup und maximale CPU-Performance auf älteren/Mittelklasse-SoCs kannst du deine eigene PC-Kopie (`GameAssembly.dll`) lokal zu optimiertem `aarch64-linux-android`-Maschinencode vorkompilieren und direkt in eine lokale AOT-APK packen (nicht-geerntete dynamische Sprungziele fallen automatisch auf den integrierten Cranelift Lazy JIT zurück):

```bash
# Direkt lokal:
./build.sh --aot "/pfad/zu/Schedule I"

# Oder reproduzierbar im Docker-Container (Linux / Windows WSL2):
docker build -t schedule1-build -f docker/Dockerfile .
docker run --rm -v "$PWD:/w" -v "/pfad/zu/Schedule I:/game:ro" -w /w \
  schedule1-build bash /w/build.sh --aot /game
```

Ergebnis: `out/Schedule1-Android-AOT-<version>.apk` (signiert & 16-KB-ausgerichtet; lokale AOT-APKs mit Code aus deiner eigenen Spielkopie nicht weiterverteilen).

### 4. Linux x86-64 Lazy-JIT-Verifikationshost bauen & testen

```bash
./build.sh --host
./build/host-lazy/s1-host-lazy "/pfad/zu/Schedule I/GameAssembly.dll" "/pfad/zu/Schedule I/Schedule I_Data"
```

### 5. Clean-Tree- & Lokalisierungs-Audit

```bash
./build.sh --audit
```

---

## Lizenz

MIT-Lizenz — siehe [LICENSE](LICENSE) und [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).
Schedule I ist eine Marke von TVGS; dieses Projekt ist ein inoffizielles, unabhängiges Kompatibilitätswerkzeug.
