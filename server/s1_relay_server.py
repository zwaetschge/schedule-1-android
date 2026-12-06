#!/usr/bin/env python3
"""Schedule I Android — Standalone Clean-Room Multiplayer Relay & Lobby Server.

Zero external dependencies (pure Python 3 asyncio). Works over LAN or Internet
(behind any NAT/CGNAT) using a single outbound TCP connection per player.

Wire framing (little-endian):
  uint32_t payload_len   (<= 4 MiB)
  uint8_t  msg_type
  uint8_t  payload[payload_len]

Message types (shared identically by LAN Host hub and Dedicated Relay Server):
  0x01 HELLO            C->S: u64 steam_id, u16 name_len, utf8 name
  0x02 HELLO_ACK        S->C: u64 steam_id, u8 ok
  0x10 LOBBY_CREATE     C->S: u64 lobby_id, u32 max_members, u32 lobby_type
  0x11 LOBBY_CREATED    S->C: u64 lobby_id, u32 eresult
  0x12 LOBBY_LIST_REQ   C->S: (empty)
  0x13 LOBBY_LIST_RESP  S->C: u16 count, [u64 lobby_id, u64 owner_id, u16 members, u16 max_members, u16 name_len, utf8 owner_name, u16 kv_cnt, [u16 klen, k, u16 vlen, v]]
  0x14 LOBBY_JOIN       C->S: u64 lobby_id  (0 = join first open lobby)
  0x15 LOBBY_ENTER      S->C: u64 lobby_id, u32 response (1=OK, 2=NotFound, 4=Full), u64 owner_id, u16 max_members,
                              u16 mem_cnt, [u64 steam_id, u16 nlen, utf8 name],
                              u16 kv_cnt,  [u16 klen, k, u16 vlen, v]
  0x16 LOBBY_LEAVE      C->S: u64 lobby_id
  0x17 LOBBY_MEMBER_UPD S->C: u64 lobby_id, u64 changed_id, u64 maker_id, u32 state_change (1=Entered,2=Left,4=Disc), u16 nlen, utf8 changed_name
  0x18 LOBBY_SET_DATA   C->S: u64 lobby_id, u16 klen, k, u16 vlen, v  (vlen=0xFFFF deletes key)
  0x19 LOBBY_DATA_UPD   S->C: u64 lobby_id, u64 member_id, u16 klen, k, u16 vlen, v
  0x1A LOBBY_CHAT_SEND  C->S: u64 lobby_id, u16 msg_len, bytes msg
  0x1B LOBBY_CHAT_MSG   S->C: u64 lobby_id, u64 sender_id, u32 chat_id, u16 msg_len, bytes msg
  0x20 P2P_OPEN         C<->S: u64 peer_steam_id, i32 virtual_port, u32 conn_token
  0x21 P2P_ACCEPT       C<->S: u64 peer_steam_id, i32 virtual_port, u32 conn_token
  0x22 P2P_CLOSE        C<->S: u64 peer_steam_id, i32 virtual_port, i32 reason
  0x23 P2P_DATA         C<->S: u64 peer_steam_id, i32 virtual_port, i32 flags, bytes payload
  0x30 PING             C->S: u64 ts
  0x31 PONG             S->C: u64 ts
"""
from __future__ import annotations

import argparse
import asyncio
import logging
import struct
import time
from dataclasses import dataclass, field

MSG_HELLO = 0x01
MSG_HELLO_ACK = 0x02
MSG_LOBBY_CREATE = 0x10
MSG_LOBBY_CREATED = 0x11
MSG_LOBBY_LIST_REQ = 0x12
MSG_LOBBY_LIST_RESP = 0x13
MSG_LOBBY_JOIN = 0x14
MSG_LOBBY_ENTER = 0x15
MSG_LOBBY_LEAVE = 0x16
MSG_LOBBY_MEMBER_UPD = 0x17
MSG_LOBBY_SET_DATA = 0x18
MSG_LOBBY_DATA_UPD = 0x19
MSG_LOBBY_CHAT_SEND = 0x1A
MSG_LOBBY_CHAT_MSG = 0x1B
MSG_P2P_OPEN = 0x20
MSG_P2P_ACCEPT = 0x21
MSG_P2P_CLOSE = 0x22
MSG_P2P_DATA = 0x23
MSG_PING = 0x30
MSG_PONG = 0x31

MAX_FRAME = 4 * 1024 * 1024

logging.basicConfig(
    level=logging.INFO,
    format="%(asctime)s [s1-relay] %(levelname)s %(message)s",
    datefmt="%H:%M:%S",
)
log = logging.getLogger("s1-relay")


def pack_str16(s: str) -> bytes:
    b = s.encode("utf-8", "replace")[:1024]
    return struct.pack("<H", len(b)) + b


def unpack_str16(buf: bytes, off: int) -> tuple[str, int]:
    (n,) = struct.unpack_from("<H", buf, off)
    off += 2
    return buf[off : off + n].decode("utf-8", "replace"), off + n


@dataclass
class Client:
    reader: asyncio.StreamReader
    writer: asyncio.StreamWriter
    addr: str
    steam_id: int = 0
    name: str = "Player"
    lobby_id: int = 0

    def send_frame(self, mtype: int, payload: bytes = b"") -> None:
        if self.writer.is_closing():
            return
        try:
            self.writer.write(struct.pack("<IB", len(payload), mtype) + payload)
        except Exception:
            pass


@dataclass
class Lobby:
    lobby_id: int
    owner_id: int
    max_members: int = 4
    lobby_type: int = 2
    members: list[int] = field(default_factory=list)
    data: dict[str, str] = field(default_factory=dict)
    next_chat_id: int = 1


class RelayServer:
    def __init__(self) -> None:
        self.clients: dict[int, Client] = {}
        self.lobbies: dict[int, Lobby] = {}

    def _broadcast_lobby(self, lob: Lobby, mtype: int, payload: bytes, exclude_id: int = 0) -> None:
        for mid in list(lob.members):
            if mid == exclude_id:
                continue
            cl = self.clients.get(mid)
            if cl:
                cl.send_frame(mtype, payload)

    def _remove_from_lobby(self, cl: Client, state_change: int = 2) -> None:
        if not cl.lobby_id:
            return
        lob = self.lobbies.get(cl.lobby_id)
        cl.lobby_id = 0
        if not lob:
            return
        if cl.steam_id in lob.members:
            lob.members.remove(cl.steam_id)
        upd = struct.pack("<QQQI", lob.lobby_id, cl.steam_id, cl.steam_id, state_change) + pack_str16(cl.name)
        self._broadcast_lobby(lob, MSG_LOBBY_MEMBER_UPD, upd, exclude_id=cl.steam_id)
        if not lob.members:
            self.lobbies.pop(lob.lobby_id, None)
            log.info("Lobby 0x%x closed (empty)", lob.lobby_id)
        elif lob.owner_id == cl.steam_id:
            lob.owner_id = lob.members[0]
            log.info("Lobby 0x%x owner migrated -> 0x%x", lob.lobby_id, lob.owner_id)

    def _build_lobby_list(self) -> bytes:
        out = bytearray(struct.pack("<H", len(self.lobbies)))
        for lob in self.lobbies.values():
            owner = self.clients.get(lob.owner_id)
            oname = owner.name if owner else "Host"
            out.extend(struct.pack("<QQHH", lob.lobby_id, lob.owner_id, len(lob.members), lob.max_members))
            out.extend(pack_str16(oname))
            out.extend(struct.pack("<H", len(lob.data)))
            for k, v in lob.data.items():
                out.extend(pack_str16(k))
                out.extend(pack_str16(v))
        return bytes(out)

    def _build_lobby_enter(self, lob: Lobby, response: int) -> bytes:
        out = bytearray(struct.pack("<QIQH", lob.lobby_id, response, lob.owner_id, lob.max_members))
        out.extend(struct.pack("<H", len(lob.members)))
        for mid in lob.members:
            mc = self.clients.get(mid)
            out.extend(struct.pack("<Q", mid))
            out.extend(pack_str16(mc.name if mc else "Player"))
        out.extend(struct.pack("<H", len(lob.data)))
        for k, v in lob.data.items():
            out.extend(pack_str16(k))
            out.extend(pack_str16(v))
        return bytes(out)

    async def handle_client(self, reader: asyncio.StreamReader, writer: asyncio.StreamWriter) -> None:
        peer = writer.get_extra_info("peername")
        addr = f"{peer[0]}:{peer[1]}" if peer else "unknown"
        cl = Client(reader=reader, writer=writer, addr=addr)
        log.info("Connected: %s", addr)
        try:
            while True:
                hdr = await reader.readexactly(5)
                plen, mtype = struct.unpack("<IB", hdr)
                if plen > MAX_FRAME:
                    log.warning("Oversized frame (%d B) from %s; closing", plen, addr)
                    break
                payload = await reader.readexactly(plen) if plen else b""
                self._dispatch(cl, mtype, payload)
                await writer.drain()
        except (asyncio.IncompleteReadError, ConnectionResetError, BrokenPipeError):
            pass
        except Exception as exc:
            log.warning("Client %s error: %s", addr, exc)
        finally:
            self._remove_from_lobby(cl, state_change=4)
            if cl.steam_id and self.clients.get(cl.steam_id) is cl:
                self.clients.pop(cl.steam_id, None)
            try:
                writer.close()
            except Exception:
                pass
            log.info("Disconnected: %s (steam_id=0x%x)", addr, cl.steam_id)

    def _dispatch(self, cl: Client, mtype: int, p: bytes) -> None:
        if mtype == MSG_PING:
            cl.send_frame(MSG_PONG, p)
            return

        if mtype == MSG_HELLO and len(p) >= 10:
            (sid,) = struct.unpack_from("<Q", p, 0)
            name, _ = unpack_str16(p, 8)
            cl.steam_id = sid
            cl.name = name or f"Player_{sid & 0xFFFF:04x}"
            self.clients[sid] = cl
            cl.send_frame(MSG_HELLO_ACK, struct.pack("<QB", sid, 1))
            log.info("HELLO %s -> steam_id=0x%x name='%s'", cl.addr, sid, cl.name)
            return

        if mtype == MSG_LOBBY_LIST_REQ:
            cl.send_frame(MSG_LOBBY_LIST_RESP, self._build_lobby_list())
            return

        if not cl.steam_id:
            return

        if mtype == MSG_LOBBY_CREATE and len(p) >= 16:
            lobby_id, max_m, ltype = struct.unpack_from("<QII", p, 0)
            self._remove_from_lobby(cl, state_change=2)
            if lobby_id == 0:
                lobby_id = 0x0186000000000000 | (int(time.time() * 1000) & 0xFFFFFFFF)
            lob = Lobby(
                lobby_id=lobby_id,
                owner_id=cl.steam_id,
                max_members=max(1, min(32, max_m)),
                lobby_type=ltype,
                members=[cl.steam_id],
            )
            self.lobbies[lobby_id] = lob
            cl.lobby_id = lobby_id
            cl.send_frame(MSG_LOBBY_CREATED, struct.pack("<QI", lobby_id, 1))
            cl.send_frame(MSG_LOBBY_ENTER, self._build_lobby_enter(lob, 1))
            log.info("Lobby 0x%x created by '%s' (0x%x, max=%d)", lobby_id, cl.name, cl.steam_id, lob.max_members)
            return

        if mtype == MSG_LOBBY_JOIN and len(p) >= 8:
            (req_id,) = struct.unpack_from("<Q", p, 0)
            lob = self.lobbies.get(req_id) if req_id != 0 else (next(iter(self.lobbies.values()), None))
            if not lob:
                cl.send_frame(MSG_LOBBY_ENTER, struct.pack("<QIQHHH", req_id, 2, 0, 0, 0, 0))
                return
            if cl.steam_id not in lob.members and len(lob.members) >= lob.max_members:
                cl.send_frame(MSG_LOBBY_ENTER, struct.pack("<QIQHHH", lob.lobby_id, 4, lob.owner_id, lob.max_members, 0, 0))
                return
            if cl.lobby_id != lob.lobby_id:
                self._remove_from_lobby(cl, state_change=2)
            if cl.steam_id not in lob.members:
                lob.members.append(cl.steam_id)
            cl.lobby_id = lob.lobby_id
            cl.send_frame(MSG_LOBBY_ENTER, self._build_lobby_enter(lob, 1))
            upd = struct.pack("<QQQI", lob.lobby_id, cl.steam_id, cl.steam_id, 1) + pack_str16(cl.name)
            self._broadcast_lobby(lob, MSG_LOBBY_MEMBER_UPD, upd, exclude_id=cl.steam_id)
            log.info("'%s' (0x%x) joined lobby 0x%x (%d/%d)", cl.name, cl.steam_id, lob.lobby_id, len(lob.members), lob.max_members)
            return

        if mtype == MSG_LOBBY_LEAVE:
            self._remove_from_lobby(cl, state_change=2)
            return

        if mtype == MSG_LOBBY_SET_DATA and len(p) >= 12:
            (lid,) = struct.unpack_from("<Q", p, 0)
            key, off = unpack_str16(p, 8)
            (vlen,) = struct.unpack_from("<H", p, off)
            lob = self.lobbies.get(lid)
            if not lob:
                return
            if vlen == 0xFFFF:
                lob.data.pop(key, None)
                vbytes = struct.pack("<H", 0xFFFF)
            else:
                val = p[off + 2 : off + 2 + vlen].decode("utf-8", "replace")
                lob.data[key] = val
                vbytes = pack_str16(val)
            upd = struct.pack("<QQ", lid, lid) + pack_str16(key) + vbytes
            self._broadcast_lobby(lob, MSG_LOBBY_DATA_UPD, upd)
            return

        if mtype == MSG_LOBBY_CHAT_SEND and len(p) >= 10:
            (lid, mlen) = struct.unpack_from("<QH", p, 0)
            msg = p[10 : 10 + mlen]
            lob = self.lobbies.get(lid)
            if not lob:
                return
            cid = lob.next_chat_id
            lob.next_chat_id += 1
            out = struct.pack("<QQIH", lid, cl.steam_id, cid, len(msg)) + msg
            self._broadcast_lobby(lob, MSG_LOBBY_CHAT_MSG, out)
            return

        # P2P virtual socket messages: rewrite first u64 from dst_steam_id -> src_steam_id and forward!
        if mtype in (MSG_P2P_OPEN, MSG_P2P_ACCEPT, MSG_P2P_CLOSE, MSG_P2P_DATA) and len(p) >= 16:
            (dst_id,) = struct.unpack_from("<Q", p, 0)
            dst = self.clients.get(dst_id)
            if dst:
                fwd = struct.pack("<Q", cl.steam_id) + p[8:]
                dst.send_frame(mtype, fwd)
            elif mtype == MSG_P2P_OPEN:
                # Peer not online -> send immediate P2P_CLOSE back
                (vport,) = struct.unpack_from("<i", p, 8)
                cl.send_frame(MSG_P2P_CLOSE, struct.pack("<Qii", dst_id, vport, 5003))
            return


async def run_server(host: str, port: int) -> None:
    relay = RelayServer()
    srv = await asyncio.start_server(relay.handle_client, host, port, limit=MAX_FRAME + 64)
    addrs = ", ".join(str(s.getsockname()) for s in (srv.sockets or []))
    log.info("Schedule I Multiplayer Relay Server listening on %s", addrs)
    async with srv:
        await srv.serve_forever()


def main() -> None:
    ap = argparse.ArgumentParser(description="Schedule I Android — Multiplayer Lobby & P2P Relay Server")
    ap.add_argument("--host", default="0.0.0.0", help="Bind address (default: 0.0.0.0)")
    ap.add_argument("--port", type=int, default=27060, help="TCP port (default: 27060)")
    args = ap.parse_args()
    try:
        asyncio.run(run_server(args.host, args.port))
    except KeyboardInterrupt:
        log.info("Shutting down.")


if __name__ == "__main__":
    main()
