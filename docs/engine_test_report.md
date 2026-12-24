# Bao cao kiem thu Game Engine - Tuan 2 (`feat/engine-tests-and-docs`)

- Baseline main: `218f8bf` (Merge PR #28, ke thua PR #26 commit `579deba`)
- Build flags: `gcc -std=gnu11 -Wall -Wextra -g -pthread`
- Cau truc moi tu `main`: `src/session.c` -> `src/session_manager.c`, tach `src/server_net.c`
- Ket qua `test_engine`: **154 PASS, 0 FAIL** (gom Ca 1–14 va `test_edge_cases`)
