# Bao cao kiem thu Game Engine - Tuan 2 (`feat/engine-tests-and-docs`)

- Baseline main: `218f8bf` (Merge PR #28, ke thua PR #26 commit `579deba`)
- Commit test edge cases: `5509608`
- Build flags: `gcc -std=gnu11 -Wall -Wextra -g -pthread`
- Cau truc moi tu `main`: `src/session.c` -> `src/session_manager.c`, tach `src/server_net.c`
- Ket qua `test_engine`: **154 PASS, 0 FAIL** (Ca 1-14 va `test_edge_cases`: FD loi `-1`, `msg_size == 0`, tan cong sau ket thuc `-6`, `destroy_match`)
- Cac bo test khac (build qua `Makefile`): `test_auth`, `test_logger`, `test_protocol`, `test_session`, `test_team`, `test_server_net`

## Smoke test build & server
- `make clean && make`: build sach `server`, `client`, `test_server_net` va cac bo test
- `timeout 3 ./server 15669`: log khoi tao luu tai `/tmp/srv_smoke.log`
- Khong bat `DEBUG_FORCE_MATCH` khi nop bai
## Tổng kết Unit Test (7 suites)

| Suite | PASS | FAIL | Trạng thái |
|---|---:|---:|---|
| `test_engine` | 154 | 0 | PASS |
| `test_team` | 116 | 0 | PASS |
| `test_auth` | 106 | 0 | PASS |
| `test_server_net` | 43 | 0 | PASS |
| `test_session` | 36 | 0 | PASS |
| `test_protocol` | 17 | 0 | PASS |
| `test_logger` | 5 | 0 | PASS |
| **Tổng cộng** | **497** | **0** | **100% PASS** |

- **E2E 2v2 (`scripts/e2e_2v2.py`, server build `-DCHEST_MIN_SEC=2 -DCHEST_MAX_SEC=4`):** **6/6 PASS** (tạo trận, `STATE_UPDATE` đủ 4 tàu, chống mở rương trùng, mua giáp/laser, trừ giáp trước HP, game over đúng đội thắng `winner=1`).
- Co DEBUG_FORCE_MATCH da duoc go khoi server (tao tran qua luong thach dau that)
