# Schedule I Android — Multiplayer Relay Server

A lightweight, zero-dependency Python 3 TCP relay & lobby server for playing **Schedule I Android** multiplayer across the Internet / NAT / mobile networks (similar to dedicated co-op relay servers).

> **Note:** For players on the **same Wi-Fi / LAN**, you do **not** need this server at all! Simply choose **LAN (Same Wi-Fi)** in the Android launcher — the host phone automatically opens a local hub and broadcasts a LAN beacon so other devices can discover and join with one tap.

## Quick Start (Direct Python)

```bash
python3 server/s1_relay_server.py --host 0.0.0.0 --port 27060
```

## Quick Start (Docker)

```bash
docker build -t schedule1-relay ./server
docker run -d --name schedule1-relay --restart unless-stopped -p 27060:27060 schedule1-relay
```

## Connecting From Android
1. Open the **Schedule I Android Launcher**.
2. Set **Multiplayer Mode** to **Custom Relay Server**.
3. Enter your server address (e.g. `myserver.example.com:27060` or `host-ip:27060`).
4. **Host:** Tap **Play Schedule I (Vulkan)** and start or load a multiplayer lobby as normal.
5. **Friends:** Tap **Scan Lobbies**, select the host's lobby, and tap **Join & Play**.
