#!/usr/bin/env bash
# [ngoài bài giảng] gcov là công cụ đo độ phủ của đề bài lớn, không nằm trong bài giảng.
#
# Chạy toàn bộ unit test (src/test_*.c) và đo độ phủ dòng (line coverage) bằng gcov.
# Chỉ sử dụng: bash, gcc, gcov, awk, timeout (và lệnh cơ bản mkdir, rm, mv, cd, pwd, dirname).
#
# Cách dùng:
#   ./scripts/coverage.sh [--min N] [--list-uncovered <file.c>]

set -u

MIN_COV=90
UNCOVERED_FILE=""

usage() {
    cat <<'EOF'
Cach dung: scripts/coverage.sh [tuy chon]
  --min N                   Nguong do phu toi thieu cho tong (a) (mac dinh: 90).
                            Thoat ma 1 neu co test FAIL hoac tong (a) < N.
  --list-uncovered <file.c> In cac dong chua duoc chay (#####) cua <file.c>.
  -h, --help                Hien thi huong dan nay.
EOF
}

while [ "$#" -gt 0 ]; do
    case "$1" in
        --min)
            if [ "$#" -lt 2 ]; then
                echo "[ERROR] Thieu gia tri cho --min" >&2
                exit 2
            fi
            if ! awk -v v="$2" 'BEGIN { exit (v ~ /^[0-9]+(\.[0-9]+)?$/ && (v + 0) <= 100) ? 0 : 1 }'; then
                echo "[ERROR] Gia tri --min khong hop le: $2" >&2
                exit 2
            fi
            MIN_COV="$2"
            shift 2
            ;;
        --list-uncovered)
            if [ "$#" -lt 2 ]; then
                echo "[ERROR] Thieu ten file cho --list-uncovered" >&2
                exit 2
            fi
            UNCOVERED_FILE="$2"
            shift 2
            ;;
        -h|--help)
            usage
            exit 0
            ;;
        *)
            echo "[ERROR] Tuy chon khong hop le: $1" >&2
            usage >&2
            exit 2
            ;;
    esac
done

# Tự chuyển về thư mục gốc repo để chạy được từ mọi vị trí
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"
cd "$REPO_ROOT" || exit 1

BUILD_DIR="build_cov"
mkdir -p "$BUILD_DIR"
# Xóa sạch artifact coverage cũ trước mỗi lần chạy để số liệu hoàn toàn mới
rm -f "$BUILD_DIR"/*.gcda "$BUILD_DIR"/*.gcno "$BUILD_DIR"/*.gcov "$BUILD_DIR"/*.o "$BUILD_DIR"/*.log "$BUILD_DIR"/test_*

# =========================================================================
# Bước 1: Biên dịch các file thư viện src/*.c (trừ server.c, client.c, test_*.c)
# =========================================================================
LIB_SRCS=()
LIB_OBJS=()
for src in src/*.c; do
    [ -e "$src" ] || continue
    base="${src##*/}"
    case "$base" in
        server.c|client.c|test_*.c)
            continue
            ;;
    esac
    obj="$BUILD_DIR/${base%.c}.o"
    if ! gcc -std=gnu11 -g -O0 --coverage -pthread -Isrc -c "$src" -o "$obj"; then
        echo "[ERROR] Bien dich thu vien that bai: $src" >&2
        exit 1
    fi
    LIB_SRCS+=("$src")
    LIB_OBJS+=("$obj")
done

# =========================================================================
# Bước 2: Biên dịch và chạy từng file src/test_*.c
# =========================================================================
echo "=== KET QUA CHAY UNIT TEST ==="
TEST_TOTAL=0
TEST_PASS=0
TEST_FAIL=0

for tsrc in src/test_*.c; do
    [ -e "$tsrc" ] || continue
    tbase="${tsrc##*/}"
    tname="${tbase%.c}"
    tobj="$BUILD_DIR/${tname}.o"
    tbin="$BUILD_DIR/${tname}"
    tlog="$BUILD_DIR/${tname}.log"
    TEST_TOTAL=$((TEST_TOTAL + 1))

    # Không bật --coverage cho file test, chỉ liên kết với thư viện đã gắn --coverage
    if ! gcc -std=gnu11 -g -O0 -pthread -Isrc -c "$tsrc" -o "$tobj" 2>"$tlog"; then
        echo "[FAIL] $tname (loi bien dich, xem $tlog)"
        TEST_FAIL=$((TEST_FAIL + 1))
        continue
    fi
    if ! gcc -std=gnu11 -g -O0 --coverage -pthread "$tobj" "${LIB_OBJS[@]}" -o "$tbin" 2>>"$tlog"; then
        echo "[FAIL] $tname (loi lien ket, xem $tlog)"
        TEST_FAIL=$((TEST_FAIL + 1))
        continue
    fi

    timeout 60 "$tbin" >"$tlog" 2>&1
    rc=$?
    if [ "$rc" -eq 0 ]; then
        echo "[PASS] $tname"
        TEST_PASS=$((TEST_PASS + 1))
    else
        echo "[FAIL] $tname (exit=$rc, xem $tlog)"
        TEST_FAIL=$((TEST_FAIL + 1))
    fi
done
echo "Tong ket test: $TEST_PASS/$TEST_TOTAL PASS, $TEST_FAIL FAIL"
echo ""

# =========================================================================
# Bước 3: Biên dịch server.c và client.c với --coverage -c (không chạy) cho tổng (b)
# =========================================================================
APP_SRCS=()
APP_OBJS=()
for src in src/server.c src/client.c; do
    [ -e "$src" ] || continue
    base="${src##*/}"
    obj="$BUILD_DIR/${base%.c}.o"
    if ! gcc -std=gnu11 -g -O0 --coverage -pthread -Isrc -c "$src" -o "$obj"; then
        echo "[ERROR] Bien dich that bai: $src" >&2
        exit 1
    fi
    APP_SRCS+=("$src")
    APP_OBJS+=("$obj")
done

# Hàm phụ: chạy gcov cho 1 cặp (src, obj), gom *.gcov vào build_cov/ và in "<pct> <lines>"
measure_file() {
    local src="$1"
    local obj="$2"
    local out
    out="$(gcov -r -o "$BUILD_DIR" "$obj" 2>/dev/null)"

    # Di chuyển toàn bộ file .gcov vừa sinh vào build_cov/ để giữ sạch thư mục gốc repo
    local gf
    for gf in *.gcov; do
        [ -e "$gf" ] && mv -f "$gf" "$BUILD_DIR/"
    done

    awk -v target="$src" '
        $0 == "File \x27" target "\x27" { found = 1; next }
        found && /^Lines executed:/ {
            s = $0
            sub(/^Lines executed:/, "", s)
            split(s, a, "% of ")
            printf "%.2f %d\n", a[1] + 0, a[2] + 0
            printed = 1
            exit
        }
        END {
            if (!printed) {
                printf "0.00 0\n"
            }
        }
    ' <<< "$out"
}

# =========================================================================
# Bước 4: Đo độ phủ và in bảng kết quả
# =========================================================================
echo "=== DO PHU DONG (LINE COVERAGE - GCOV) ==="
printf "| %-20s | %8s | %8s | %-10s |\n" "File" "So dong" "%" "Danh dau"
printf "| %-20s | %8s | %8s | %-10s |\n" "--------------------" "--------" "--------" "----------"

LIB_LINES_TOTAL=0
LIB_LINES_COV=0

for i in "${!LIB_SRCS[@]}"; do
    src="${LIB_SRCS[$i]}"
    obj="${LIB_OBJS[$i]}"
    read -r pct lines <<< "$(measure_file "$src" "$obj")"

    cov="$(awk -v p="$pct" -v n="$lines" 'BEGIN { printf "%d", int(p * n / 100.0 + 0.5) }')"
    mark="$(awk -v p="$pct" 'BEGIN { print (p + 0 < 90.0) ? "THIEU" : "OK" }')"

    LIB_LINES_TOTAL=$((LIB_LINES_TOTAL + lines))
    LIB_LINES_COV=$((LIB_LINES_COV + cov))

    printf "| %-20s | %8d | %7.2f%% | %-10s |\n" "$src" "$lines" "$pct" "$mark"
done

ALL_LINES_TOTAL="$LIB_LINES_TOTAL"
ALL_LINES_COV="$LIB_LINES_COV"

printf "| %-20s | %8s | %8s | %-10s |\n" "--------------------" "--------" "--------" "----------"
for i in "${!APP_SRCS[@]}"; do
    src="${APP_SRCS[$i]}"
    obj="${APP_OBJS[$i]}"
    read -r pct lines <<< "$(measure_file "$src" "$obj")"

    cov="$(awk -v p="$pct" -v n="$lines" 'BEGIN { printf "%d", int(p * n / 100.0 + 0.5) }')"
    ALL_LINES_TOTAL=$((ALL_LINES_TOTAL + lines))
    ALL_LINES_COV=$((ALL_LINES_COV + cov))

    printf "| %-20s | %8d | %7.2f%% | %-10s |\n" "$src" "$lines" "$pct" "THIEU*"
done

PCT_LIB="$(awk -v c="$LIB_LINES_COV" -v t="$LIB_LINES_TOTAL" 'BEGIN { printf "%.2f", (t > 0) ? (100.0 * c / t) : 0.0 }')"
PCT_ALL="$(awk -v c="$ALL_LINES_COV" -v t="$ALL_LINES_TOTAL" 'BEGIN { printf "%.2f", (t > 0) ? (100.0 * c / t) : 0.0 }')"

echo ""
echo "Tong (a) thu vien co test duoc   : $LIB_LINES_COV/$LIB_LINES_TOTAL dong (${PCT_LIB}%)"
echo "Tong (b) tinh them server/client : $ALL_LINES_COV/$ALL_LINES_TOTAL dong (${PCT_ALL}%)  (*khong chay trong unit test)"

# =========================================================================
# Bước 5: Tùy chọn --list-uncovered <file.c>
# =========================================================================
if [ -n "$UNCOVERED_FILE" ]; then
    target_base="${UNCOVERED_FILE##*/}"
    gcov_file="$BUILD_DIR/${target_base}.gcov"
    echo ""
    echo "=== CAC DONG CHUA CHAY (#####) TRONG ${target_base} ==="
    if [ ! -f "$gcov_file" ]; then
        echo "[ERROR] Khong tim thay file gcov: $gcov_file" >&2
        exit 1
    fi
    awk '
        /^[[:space:]]*#####:/ {
            line = $0
            sub(/^[[:space:]]*#####:[[:space:]]*/, "", line)
            colon = index(line, ":")
            lno = substr(line, 1, colon - 1)
            code = substr(line, colon + 1)
            printf "  L%-4s:%s\n", lno, code
            cnt++
        }
        END {
            if (cnt == 0) {
                print "  (Khong con dong nao chua chay)"
            } else {
                printf "Tong so dong chua chay: %d\n", cnt
            }
        }
    ' "$gcov_file"
fi

# =========================================================================
# Bước 6: Kiểm tra điều kiện đạt theo --min N và kết quả test
# =========================================================================
BELOW_MIN="$(awk -v a="$PCT_LIB" -v m="$MIN_COV" 'BEGIN { print (a + 0 < m + 0) ? 1 : 0 }')"
if [ "$TEST_FAIL" -gt 0 ] || [ "$BELOW_MIN" -eq 1 ]; then
    echo ""
    echo "[RESULT] CHUA DAT (TEST_FAIL=$TEST_FAIL, Tong (a)=${PCT_LIB}%, nguong --min=${MIN_COV}%)"
    exit 1
fi

echo ""
echo "[RESULT] DAT (tat ca test PASS, Tong (a)=${PCT_LIB}% >= ${MIN_COV}%)"
exit 0
