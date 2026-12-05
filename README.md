# KeyLoft

**English | [中文](#中文)**

A mini Redis-compatible key-value server written in plain C — no third-party dependencies, ~1000 lines of code, readable in one sitting.

Built to answer the interview question *"do you really understand Redis?"* by implementing the interesting parts from scratch:

- **RESP2 protocol** — incremental parser (multi-byte feeds, partial packets), inline command support, exact wire-format replies. Works with `redis-cli`, `telnet`, and any Redis client library.
- **Single-threaded `select()` event loop** — the same architecture shape as Redis's `ae`: non-blocking sockets, per-client buffers, periodic housekeeping ticks.
- **TTL, two ways** — lazy expiration on lookup + active expiration cycle that scans with a rotating cursor (Redis's `activeExpireCycle` strategy, simplified).
- **AOF persistence** — write commands are appended in RESP wire format; replay on startup tolerates a truncated tail (crash-safe, like real AOF).
- **Sampled-LRU eviction** — `--maxmemory` with random sampling, mirroring Redis's approximate LRU.
- **14 commands** — `GET SET (EX/PX/NX/XX) DEL EXISTS EXPIRE TTL PTTL INCR DECR KEYS DBSIZE FLUSHALL TYPE PING ECHO`.

## Quick start

```bash
# Linux / macOS
make
./keyloft-server -p 6379
./kl_tests        # 142 assertions, all green
```

```bat
:: Windows (Visual Studio developer prompt)
build.bat
keyloft-server.exe -p 6379
kl_tests.exe
```

Then, from any Redis client:

```
$ redis-cli -p 6379
127.0.0.1:6379> SET name keyloft EX 60
OK
127.0.0.1:6379> GET name
"keyloft"
127.0.0.1:6379> INCR hits
(integer) 1
127.0.0.1:6379> TTL name
(integer) 60
```

Or plain telnet (inline commands are supported):

```
$ telnet localhost 6379
PING
+PONG
```

## Persistence demo

```bash
./keyloft-server -p 6391 --aof dump.aof
# SET name keyloft ; INCR hits ×2 ... kill the process ...
./keyloft-server -p 6391 --aof dump.aof
# KeyLoft 1.0.0 listening on port 6391, aof=dump.aof (replayed 3 cmds)
# GET name -> "keyloft"   (survived the restart)
```

## Source map

| File | What it teaches |
|------|-----------------|
| `src/resp.c` | Wire-protocol parsing: incremental, binary-safe framing, inline fallback |
| `src/eventloop.c` | Non-blocking IO with `select()`, client buffer management, flush-before-close |
| `src/db.c` | Chained hash table, lazy + active TTL, sampled-LRU eviction |
| `src/commands.c` | Command table, SET option parsing, integer overflow guards |
| `src/aof.c` | Write-command journaling + crash-tolerant replay |

## Honest limitations

Deliberate simplifications, all documented in code:

- Values are NUL-unsafe C strings (no binary-safe values)
- No progressive rehash (rehash is atomic), no `O(1)` random-entry sampling
- Inline commands are whitespace-split (no quoting)
- No replication, transactions, or Lua — out of scope for a teaching codebase

## License

MIT

---

# 中文

**用纯 C 手写的迷你 Redis：RESP2 协议 + select 事件循环 + 双路 TTL 过期 + AOF 持久化 + 采样 LRU 淘汰，零第三方依赖，约 1000 行。**

写它的目的：回答面试题「你真的懂 Redis 吗」——最好的回答不是背八股，而是把有趣的每个零件亲手实现一遍。

- **RESP2 协议解析器**：增量解析（分包、半包都能处理）、支持 inline 命令、字节级精确回包。可以直接用 `redis-cli`、`telnet` 或任何 Redis 客户端连接。
- **单线程 select 事件循环**：与 Redis `ae` 同构——非阻塞 socket、每客户端读写缓冲、周期性巡检。
- **TTL 双路过期**：访问时惰性删除 + 带游标的主动扫描周期（对应 Redis 的 `activeExpireCycle` 思路）。
- **AOF 持久化**：写命令以 RESP 线上格式追加；启动重放容忍尾部截断（崩溃安全，与真实 AOF 一致）。
- **采样 LRU 淘汰**：`--maxmemory` 限流 + 随机采样淘汰，对应 Redis 的近似 LRU。
- **14 个命令**：`GET SET (EX/PX/NX/XX) DEL EXISTS EXPIRE TTL PTTL INCR DECR KEYS DBSIZE FLUSHALL TYPE PING ECHO`。

## 快速开始

```bash
make && ./kl_tests      # 142 个断言全绿
./keyloft-server -p 6379
```

Windows 用 `build.bat`（VS 开发者命令行），或直接去 [Releases](../../releases) 下载编译好的 `keyloft-server.exe`。

## 学到什么

| 文件 | 知识点 |
|------|--------|
| `src/resp.c` | 协议解析：增量状态、二进制安全分帧、inline 降级 |
| `src/eventloop.c` | `select()` 非阻塞 IO、客户端缓冲管理、关闭前冲刷 |
| `src/db.c` | 链式哈希表、惰性+主动双路 TTL、采样 LRU |
| `src/commands.c` | 命令表分发、SET 选项解析、整数溢出防护 |
| `src/aof.c` | 写命令日志 + 崩溃容忍重放 |

## 诚实的局限

教学代码库的刻意简化，均在代码中注明：值为 NUL 不安全的 C 字符串、无渐进式 rehash、inline 命令不支持引号、无复制/事务/Lua。

## License

MIT
