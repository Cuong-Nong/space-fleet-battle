#include "protocol.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <unistd.h>
#include <pthread.h>
#include <sys/types.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>

static int pass_count = 0;
static int fail_count = 0;

static void check(const char *name, int condition) {
    if (condition) {
        printf("[PASS] %s\n", name);
        pass_count++;
    } else {
        printf("[FAIL] %s\n", name);
        fail_count++;
    }
}

/* Tạo socket lắng nghe trên 127.0.0.1, cổng 0 để OS tự cấp cổng rảnh */
static int create_listener(int *out_port) {
    // Theo bài giảng mục 2.3: tạo TCP socket bằng socket(AF_INET, SOCK_STREAM, IPPROTO_TCP)
    int listen_fd = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (listen_fd < 0) {
        perror("socket");
        return -1;
    }

    // [ngoài bài giảng] Dùng setsockopt(SO_REUSEADDR) để tránh lỗi cổng bận khi chạy test liên tiếp
    int opt = 1;
    setsockopt(listen_fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    // Theo bài giảng mục 2.2: khởi tạo struct sockaddr_in cho IPv4 loopback 127.0.0.1 bằng inet_addr()
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = inet_addr("127.0.0.1");
    // [ngoài bài giảng] Đặt sin_port = 0 để HĐH tự cấp cổng rảnh thay vì cổng cố định (như 9000 ở mục 2.3)
    addr.sin_port = 0;

    // Theo bài giảng mục 2.3: gắn địa chỉ bằng bind() và chuyển sang trạng thái chờ bằng listen()
    if (bind(listen_fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        perror("bind");
        close(listen_fd);
        return -1;
    }

    if (listen(listen_fd, 1) < 0) {
        perror("listen");
        close(listen_fd);
        return -1;
    }

    // [ngoài bài giảng] Dùng getsockname() và ntohs() lấy cổng thực tế HĐH đã cấp cho bộ test tự động
    socklen_t addr_len = sizeof(addr);
    if (getsockname(listen_fd, (struct sockaddr *)&addr, &addr_len) < 0) {
        perror("getsockname");
        close(listen_fd);
        return -1;
    }

    *out_port = ntohs(addr.sin_port);
    return listen_fd;
}

/* Kết nối socket tới cổng loopback chỉ định */
static int connect_to_port(int port) {
    // Theo bài giảng mục 2.3: tạo TCP client socket với IPPROTO_TCP
    int client_fd = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (client_fd < 0) {
        perror("socket client");
        return -1;
    }

    // Theo bài giảng mục 2.2 & 2.3: điền địa chỉ loopback 127.0.0.1, cổng htons(port) và gọi connect()
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = inet_addr("127.0.0.1");
    addr.sin_port = htons(port);

    if (connect(client_fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        perror("connect");
        close(client_fd);
        return -1;
    }

    return client_fd;
}

/* =========================================================================
 * Ca 1: Gửi liền 3 gói khác nhau (thử nghiệm "dính gói")
 * ========================================================================= */
static void *sender_case1(void *arg) {
    int port = *(int *)arg;
    int fd = connect_to_port(port);
    if (fd < 0) return NULL;

    Packet p1, p2, p3;
    packet_set(&p1, CMD_REGISTER, "alice|secret123");
    packet_set(&p2, CMD_LOGIN, "bob|pass456");
    packet_set(&p3, CMD_LOGOUT, "");

    /* Gửi liên tiếp 3 gói tin */
    send_packet(fd, &p1);
    send_packet(fd, &p2);
    send_packet(fd, &p3);

    close(fd);
    return NULL;
}

static int test_case1(void) {
    int port = 0;
    int listen_fd = create_listener(&port);
    if (listen_fd < 0) return 0;

    // Theo bài giảng mục 3.4: tạo luồng gửi bằng pthread_create() và đợi kết thúc bằng pthread_join()
    pthread_t tid;
    pthread_create(&tid, NULL, sender_case1, &port);

    // Theo bài giảng mục 2.3: chấp nhận kết nối bằng accept()
    int recv_fd = accept(listen_fd, NULL, NULL);
    close(listen_fd);
    if (recv_fd < 0) {
        pthread_join(tid, NULL);
        return 0;
    }

    Packet r1, r2, r3;
    int ok1 = (recv_packet(recv_fd, &r1) == 1 &&
               r1.header.command_type == CMD_REGISTER &&
               strcmp(r1.payload, "alice|secret123") == 0);

    int ok2 = (recv_packet(recv_fd, &r2) == 1 &&
               r2.header.command_type == CMD_LOGIN &&
               strcmp(r2.payload, "bob|pass456") == 0);

    int ok3 = (recv_packet(recv_fd, &r3) == 1 &&
               r3.header.command_type == CMD_LOGOUT &&
               strcmp(r3.payload, "") == 0);

    close(recv_fd);
    pthread_join(tid, NULL);
    return (ok1 && ok2 && ok3);
}

/* =========================================================================
 * Ca 2: Bên gửi ghi từng 1-3 byte bằng send() thô kèm usleep (thử "tách gói")
 * ========================================================================= */
static void *sender_case2(void *arg) {
    int port = *(int *)arg;
    int fd = connect_to_port(port);
    if (fd < 0) return NULL;

    const char *payload_text = "target_alpha|weapon_laser";
    size_t payload_len = strlen(payload_text);

    PacketHeader hdr;
    hdr.payload_len = htonl((int32_t)payload_len);
    hdr.command_type = htonl(CMD_ATTACK);

    size_t total_bytes = sizeof(hdr) + payload_len;
    char buffer[sizeof(hdr) + 256];
    memcpy(buffer, &hdr, sizeof(hdr));
    memcpy(buffer + sizeof(hdr), payload_text, payload_len);

    /* Gửi ngắt quãng từng 1-3 byte một */
    size_t sent = 0;
    while (sent < total_bytes) {
        size_t chunk = (total_bytes - sent >= 3) ? (sent % 3 + 1) : (total_bytes - sent);
        send(fd, buffer + sent, chunk, 0);
        sent += chunk;
        // [ngoài bài giảng] Dùng usleep() tạo trễ nhỏ để buộc TCP tách gói khi kiểm thử (bài tập 2.1)
        usleep(2000);
    }

    close(fd);
    return NULL;
}

static int test_case2(void) {
    int port = 0;
    int listen_fd = create_listener(&port);
    if (listen_fd < 0) return 0;

    pthread_t tid;
    pthread_create(&tid, NULL, sender_case2, &port);

    int recv_fd = accept(listen_fd, NULL, NULL);
    close(listen_fd);
    if (recv_fd < 0) {
        pthread_join(tid, NULL);
        return 0;
    }

    Packet r;
    int ret = recv_packet(recv_fd, &r);
    int ok = (ret == 1 &&
              r.header.command_type == CMD_ATTACK &&
              r.header.payload_len == (int32_t)strlen("target_alpha|weapon_laser") &&
              strcmp(r.payload, "target_alpha|weapon_laser") == 0);

    close(recv_fd);
    pthread_join(tid, NULL);
    return ok;
}

/* =========================================================================
 * Ca 3: Payload rỗng (payload_len = 0)
 * ========================================================================= */
static void *sender_case3(void *arg) {
    int port = *(int *)arg;
    int fd = connect_to_port(port);
    if (fd < 0) return NULL;

    Packet p;
    packet_set(&p, CMD_START_GAME, "");
    send_packet(fd, &p);

    close(fd);
    return NULL;
}

static int test_case3(void) {
    int port = 0;
    int listen_fd = create_listener(&port);
    if (listen_fd < 0) return 0;

    pthread_t tid;
    pthread_create(&tid, NULL, sender_case3, &port);

    int recv_fd = accept(listen_fd, NULL, NULL);
    close(listen_fd);
    if (recv_fd < 0) {
        pthread_join(tid, NULL);
        return 0;
    }

    Packet r;
    int ret = recv_packet(recv_fd, &r);
    int ok = (ret == 1 &&
              r.header.command_type == CMD_START_GAME &&
              r.header.payload_len == 0 &&
              r.payload[0] == '\0');

    close(recv_fd);
    pthread_join(tid, NULL);
    return ok;
}

/* =========================================================================
 * Ca 4: Payload dài đúng MAX_LEN byte (1024 byte)
 * ========================================================================= */
static void *sender_case4(void *arg) {
    int port = *(int *)arg;
    int fd = connect_to_port(port);
    if (fd < 0) return NULL;

    Packet p;
    p.header.command_type = CMD_NOTIFY;
    p.header.payload_len = MAX_LEN;
    memset(p.payload, 'A', MAX_LEN);
    p.payload[MAX_LEN] = '\0';

    send_packet(fd, &p);

    close(fd);
    return NULL;
}

static int test_case4(void) {
    int port = 0;
    int listen_fd = create_listener(&port);
    if (listen_fd < 0) return 0;

    pthread_t tid;
    pthread_create(&tid, NULL, sender_case4, &port);

    int recv_fd = accept(listen_fd, NULL, NULL);
    close(listen_fd);
    if (recv_fd < 0) {
        pthread_join(tid, NULL);
        return 0;
    }

    char expected[MAX_LEN + 1];
    memset(expected, 'A', MAX_LEN);
    expected[MAX_LEN] = '\0';

    Packet r;
    int ret = recv_packet(recv_fd, &r);
    int ok = (ret == 1 &&
              r.header.command_type == CMD_NOTIFY &&
              r.header.payload_len == MAX_LEN &&
              memcmp(r.payload, expected, MAX_LEN) == 0 &&
              r.payload[MAX_LEN] == '\0');

    close(recv_fd);
    pthread_join(tid, NULL);
    return ok;
}

/* =========================================================================
 * Ca 5: Header ghi tay có payload_len = MAX_LEN + 1 và payload_len âm -> trả -1
 * ========================================================================= */
static void *sender_case5(void *arg) {
    int port = *(int *)arg;
    int fd = connect_to_port(port);
    if (fd < 0) return NULL;

    /* Gửi header có payload_len = MAX_LEN + 1 */
    PacketHeader hdr1;
    hdr1.payload_len = htonl(MAX_LEN + 1);
    hdr1.command_type = htonl(CMD_BUY_ITEM);
    send(fd, &hdr1, sizeof(hdr1), 0);

    /* Chờ một chút trước khi gửi tiếp sub-case */
    usleep(5000);

    /* Gửi header có payload_len âm (-1) */
    PacketHeader hdr2;
    hdr2.payload_len = htonl(-1);
    hdr2.command_type = htonl(CMD_BUY_ITEM);
    send(fd, &hdr2, sizeof(hdr2), 0);

    close(fd);
    return NULL;
}

static int test_case5(void) {
    int port = 0;
    int listen_fd = create_listener(&port);
    if (listen_fd < 0) return 0;

    pthread_t tid;
    pthread_create(&tid, NULL, sender_case5, &port);

    int recv_fd = accept(listen_fd, NULL, NULL);
    close(listen_fd);
    if (recv_fd < 0) {
        pthread_join(tid, NULL);
        return 0;
    }

    Packet r1, r2;
    /* Cả 2 lần đều phải trả về -1 do payload_len không hợp lệ */
    int ret1 = recv_packet(recv_fd, &r1);
    int ret2 = recv_packet(recv_fd, &r2);

    int ok = (ret1 == -1 && ret2 == -1);

    close(recv_fd);
    pthread_join(tid, NULL);
    return ok;
}

/* =========================================================================
 * Ca 6: Bên gửi close() ngay sau 1 gói: nhận gói đó rồi lần sau trả 0
 * ========================================================================= */
static void *sender_case6(void *arg) {
    int port = *(int *)arg;
    int fd = connect_to_port(port);
    if (fd < 0) return NULL;

    Packet p;
    packet_set(&p, CMD_LEAVE_TEAM, "");
    send_packet(fd, &p);

    /* Đóng kết nối ngay lập tức */
    close(fd);
    return NULL;
}

static int test_case6(void) {
    int port = 0;
    int listen_fd = create_listener(&port);
    if (listen_fd < 0) return 0;

    pthread_t tid;
    pthread_create(&tid, NULL, sender_case6, &port);

    int recv_fd = accept(listen_fd, NULL, NULL);
    close(listen_fd);
    if (recv_fd < 0) {
        pthread_join(tid, NULL);
        return 0;
    }

    Packet r1, r2;
    int ret1 = recv_packet(recv_fd, &r1);
    int ok1 = (ret1 == 1 && r1.header.command_type == CMD_LEAVE_TEAM);

    /* Lần nhận tiếp theo bên kia đã đóng kết nối sạch sẽ nên trả 0 */
    int ret2 = recv_packet(recv_fd, &r2);
    int ok2 = (ret2 == 0);

    close(recv_fd);
    pthread_join(tid, NULL);
    return (ok1 && ok2);
}

/* =========================================================================
 * Ca 7: Bên gửi chỉ gửi 5 byte đầu của header rồi close() -> trả -1
 * ========================================================================= */
static void *sender_case7(void *arg) {
    int port = *(int *)arg;
    int fd = connect_to_port(port);
    if (fd < 0) return NULL;

    char partial_hdr[5] = {0x00, 0x00, 0x00, 0x04, 0x00};
    send(fd, partial_hdr, 5, 0);

    /* Đóng giữa chừng khi chưa gửi đủ 8 byte header */
    close(fd);
    return NULL;
}

static int test_case7(void) {
    int port = 0;
    int listen_fd = create_listener(&port);
    if (listen_fd < 0) return 0;

    pthread_t tid;
    pthread_create(&tid, NULL, sender_case7, &port);

    int recv_fd = accept(listen_fd, NULL, NULL);
    close(listen_fd);
    if (recv_fd < 0) {
        pthread_join(tid, NULL);
        return 0;
    }

    Packet r;
    int ret = recv_packet(recv_fd, &r);
    /* Đóng kết nối giữa chừng gói tin phải trả về -1 */
    int ok = (ret == -1);

    close(recv_fd);
    pthread_join(tid, NULL);
    return ok;
}

/* =========================================================================
 * Ca 8: packet_set với pkt NULL, payload NULL, và payload dài hơn MAX_LEN
 * ========================================================================= */
static int test_case8_packet_set_edges(void) {
    Packet pkt;
    char over_buf[MAX_LEN + 64];

    /* pkt == NULL: không crash */
    packet_set(NULL, CMD_OK, "ignored");

    /* payload == NULL -> payload_len = 0, chuỗi rỗng */
    memset(&pkt, 0x55, sizeof(pkt));
    packet_set(&pkt, CMD_NOTIFY, NULL);
    int ok_null = (pkt.header.command_type == CMD_NOTIFY &&
                   pkt.header.payload_len == 0 &&
                   pkt.payload[0] == '\0');

    /* payload dài hơn MAX_LEN -> cắt đúng MAX_LEN byte và kết thúc '\0' */
    memset(over_buf, 'Z', sizeof(over_buf) - 1);
    over_buf[sizeof(over_buf) - 1] = '\0';
    packet_set(&pkt, CMD_NOTIFY, over_buf);
    int ok_trunc = (pkt.header.command_type == CMD_NOTIFY &&
                    pkt.header.payload_len == MAX_LEN &&
                    pkt.payload[MAX_LEN] == '\0' &&
                    memcmp(pkt.payload, over_buf, MAX_LEN) == 0);

    return ok_null && ok_trunc;
}

/* =========================================================================
 * Ca 9: send_packet với pkt NULL, payload_len ngoài [0, MAX_LEN], fd không hợp lệ
 * ========================================================================= */
static int test_case9_send_packet_invalid_args(void) {
    Packet pkt;
    packet_set(&pkt, CMD_OK, "hello");

    int ok_null = (send_packet(1, NULL) == -1);

    pkt.header.payload_len = -1;
    int ok_neg = (send_packet(1, &pkt) == -1);

    pkt.header.payload_len = MAX_LEN + 1;
    int ok_over = (send_packet(1, &pkt) == -1);

    packet_set(&pkt, CMD_OK, "hello");
    int ok_badfd = (send_packet(-1, &pkt) < 0);

    return ok_null && ok_neg && ok_over && ok_badfd;
}

/* =========================================================================
 * Ca 10: send_packet khi bên nhận đã đóng socket (MSG_NOSIGNAL ngăn SIGPIPE)
 * ========================================================================= */
static int test_case10_send_packet_closed_peer(void) {
    int port = 0;
    int listen_fd = create_listener(&port);
    if (listen_fd < 0) return 0;

    int send_fd = connect_to_port(port);
    int recv_fd = (send_fd >= 0) ? accept(listen_fd, NULL, NULL) : -1;
    close(listen_fd);
    if (send_fd < 0 || recv_fd < 0) {
        if (send_fd >= 0) close(send_fd);
        if (recv_fd >= 0) close(recv_fd);
        return 0;
    }

    /* Bên nhận đóng kết nối ngay trước khi bên gửi truyền gói */
    close(recv_fd);
    usleep(10000);

    Packet pkt;
    packet_set(&pkt, CMD_NOTIFY, "payload_to_closed_peer");

    /*
     * Gửi lặp trên TCP loopback: gói đầu hoặc gói kế tiếp sẽ gặp RST/EPIPE;
     * cờ MSG_NOSIGNAL trong protocol.c (mục 2.3) ngăn SIGPIPE làm dừng tiến trình và trả < 0.
     */
    int got_error = 0;
    for (int i = 0; i < 16; i++) {
        if (send_packet(send_fd, &pkt) < 0) {
            got_error = 1;
            break;
        }
        usleep(5000);
    }

    close(send_fd);
    return got_error;
}

/* =========================================================================
 * Ca 11: recv_packet với pkt NULL, fd không hợp lệ, đóng giữa payload hoặc ngay sau header
 * ========================================================================= */
static void *sender_partial_payload(void *arg) {
    int port = *(int *)arg;
    int fd = connect_to_port(port);
    if (fd < 0) return NULL;

    PacketHeader hdr;
    hdr.payload_len = htonl(20);
    hdr.command_type = htonl(CMD_NOTIFY);
    send(fd, &hdr, sizeof(hdr), 0);
    /* Chỉ gửi 5/20 byte payload rồi đóng kết nối giữa chừng */
    send(fd, "12345", 5, 0);
    close(fd);
    return NULL;
}

static void *sender_header_no_payload(void *arg) {
    int port = *(int *)arg;
    int fd = connect_to_port(port);
    if (fd < 0) return NULL;

    PacketHeader hdr;
    hdr.payload_len = htonl(10);
    hdr.command_type = htonl(CMD_NOTIFY);
    send(fd, &hdr, sizeof(hdr), 0);
    /* Đóng ngay sau header khi chưa gửi byte payload nào */
    close(fd);
    return NULL;
}

static int run_recv_failure_with_sender(void *(*sender_fn)(void *)) {
    int port = 0;
    int listen_fd = create_listener(&port);
    if (listen_fd < 0) return 0;

    pthread_t tid;
    pthread_create(&tid, NULL, sender_fn, &port);

    int recv_fd = accept(listen_fd, NULL, NULL);
    close(listen_fd);
    if (recv_fd < 0) {
        pthread_join(tid, NULL);
        return 0;
    }

    Packet r;
    int ret = recv_packet(recv_fd, &r);
    close(recv_fd);
    pthread_join(tid, NULL);
    return (ret == -1);
}

static int test_case11_recv_packet_errors(void) {
    Packet r;
    int ok_null = (recv_packet(1, NULL) == -1);
    int ok_badfd = (recv_packet(-1, &r) == -1);
    int ok_partial = run_recv_failure_with_sender(sender_partial_payload);
    int ok_no_payload = run_recv_failure_with_sender(sender_header_no_payload);

    return ok_null && ok_badfd && ok_partial && ok_no_payload;
}

/* =========================================================================
 * Ca 12: Nhánh EINTR trong recv_all() bằng SIGUSR1 không bật SA_RESTART
 * [ngoài bài giảng] Dùng sigaction() không có SA_RESTART và pthread_kill() để
 * ngắt recv() đang chờ dữ liệu, kiểm chứng recv_all() thử lại đúng khi gặp EINTR.
 * ========================================================================= */
static volatile sig_atomic_t eintr_signal_received = 0;

static void handle_test_sigusr1(int sig) {
    (void)sig;
    eintr_signal_received = 1;
}

typedef struct {
    int recv_fd;
    int ret;
    Packet pkt;
} RecvEintrArg;

static void *receiver_eintr_thread(void *arg) {
    RecvEintrArg *ctx = (RecvEintrArg *)arg;
    ctx->ret = recv_packet(ctx->recv_fd, &ctx->pkt);
    return NULL;
}

static int test_case12_recv_eintr_retry(void) {
    struct sigaction sa;
    struct sigaction old_sa;

    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = handle_test_sigusr1;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0; /* Cố ý không đặt SA_RESTART để recv() trả về EINTR */
    if (sigaction(SIGUSR1, &sa, &old_sa) < 0) {
        return 0;
    }

    int port = 0;
    int listen_fd = create_listener(&port);
    if (listen_fd < 0) {
        sigaction(SIGUSR1, &old_sa, NULL);
        return 0;
    }

    int send_fd = connect_to_port(port);
    int recv_fd = (send_fd >= 0) ? accept(listen_fd, NULL, NULL) : -1;
    close(listen_fd);
    if (send_fd < 0 || recv_fd < 0) {
        if (send_fd >= 0) close(send_fd);
        if (recv_fd >= 0) close(recv_fd);
        sigaction(SIGUSR1, &old_sa, NULL);
        return 0;
    }

    eintr_signal_received = 0;
    RecvEintrArg ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.recv_fd = recv_fd;

    pthread_t tid;
    pthread_create(&tid, NULL, receiver_eintr_thread, &ctx);

    /* Đợi luồng nhận vào recv() rồi gửi SIGUSR1 gây EINTR */
    usleep(30000);
    pthread_kill(tid, SIGUSR1);
    usleep(20000);

    /* Sau khi bị ngắt EINTR và lặp lại, gửi gói hợp lệ để recv_packet() hoàn tất */
    Packet p;
    packet_set(&p, CMD_OK, "after_eintr");
    send_packet(send_fd, &p);

    pthread_join(tid, NULL);
    close(send_fd);
    close(recv_fd);
    sigaction(SIGUSR1, &old_sa, NULL);

    return (eintr_signal_received == 1 &&
            ctx.ret == 1 &&
            ctx.pkt.header.command_type == CMD_OK &&
            strcmp(ctx.pkt.payload, "after_eintr") == 0);
}

/* =========================================================================
 * Ca 13-17: Tầng nội dung (serialize, deserialize, validate)
 * ========================================================================= */
static int test_case13_command_table(void) {
    return strcmp(protocol_cmd_name(CMD_LOGIN), "LOGIN") == 0 &&
           strcmp(protocol_cmd_name(CMD_ERROR), "ERROR") == 0 &&
           protocol_cmd_name(0) == NULL && protocol_cmd_name(999) == NULL &&
           protocol_cmd_from_name("login") == CMD_LOGIN &&
           protocol_cmd_from_name("Repair") == CMD_REPAIR &&
           protocol_cmd_from_name("STATE_UPDATE") == -1 && /* chỉ Server gửi */
           protocol_cmd_from_name("NOPE") == -1 &&
           protocol_cmd_from_name(NULL) == -1 &&
           protocol_is_client_cmd(CMD_ATTACK) && !protocol_is_client_cmd(CMD_NOTIFY) &&
           strcmp(protocol_cmd_usage(CMD_REGISTER), "username|password") == 0 &&
           strcmp(protocol_cmd_usage(12345), "") == 0;
}

static int test_case14_serialize(void) {
    Packet pkt;
    const char *ok[] = {"alpha", "Demo1234"};
    const char *bad[] = {"al|pha", "x"};
    const char *with_null[] = {"7", NULL};
    char big[MAX_LEN];
    memset(big, 'a', sizeof(big) - 1);
    big[sizeof(big) - 1] = '\0'; /* 1023 byte */
    const char *too_long[] = {big, "ab"}; /* 1023 + 1 + 2 > MAX_LEN */
    const char *exact[] = {big};

    int r1 = protocol_serialize(&pkt, CMD_LOGIN, ok, 2) == 0 &&
             pkt.header.command_type == CMD_LOGIN &&
             pkt.header.payload_len == 14 && strcmp(pkt.payload, "alpha|Demo1234") == 0;
    int r2 = protocol_serialize(&pkt, CMD_LOGOUT, NULL, 0) == 0 && pkt.header.payload_len == 0;
    int r3 = protocol_serialize(&pkt, CMD_CHEST_ANSWER, with_null, 2) == 0 &&
             strcmp(pkt.payload, "7|") == 0;
    int r4 = protocol_serialize(&pkt, CMD_LOGIN, bad, 2) == -1;
    int r5 = protocol_serialize(&pkt, CMD_LOGIN, too_long, 2) == -1;
    int r6 = protocol_serialize(&pkt, CMD_NOTIFY, exact, 1) == 0 &&
             pkt.header.payload_len == MAX_LEN - 1;
    int r7 = protocol_serialize(NULL, CMD_LOGIN, ok, 2) == -1 &&
             protocol_serialize(&pkt, CMD_LOGIN, NULL, 2) == -1 &&
             protocol_serialize(&pkt, CMD_LOGIN, ok, -1) == -1;
    return r1 && r2 && r3 && r4 && r5 && r6 && r7;
}

static int test_case15_deserialize(void) {
    Packet pkt;
    char buf[MAX_LEN + 1];
    char small[4];
    char *f[PROTOCOL_MAX_FIELDS];

    packet_set(&pkt, CMD_STATE_UPDATE, "pilot|900|300|1200");
    int r1 = protocol_deserialize(&pkt, buf, sizeof(buf), f, PROTOCOL_MAX_FIELDS) == 4 &&
             strcmp(f[0], "pilot") == 0 && strcmp(f[3], "1200") == 0 &&
             strcmp(pkt.payload, "pilot|900|300|1200") == 0; /* không sửa packet gốc */

    packet_set(&pkt, CMD_LOGOUT, "");
    int r2 = protocol_deserialize(&pkt, buf, sizeof(buf), f, 1) == 1 && f[0][0] == '\0';

    packet_set(&pkt, CMD_NOTIFY, "a||b|");
    int r3 = protocol_deserialize(&pkt, buf, sizeof(buf), f, 8) == 4 &&
             f[1][0] == '\0' && strcmp(f[2], "b") == 0 && f[3][0] == '\0';

    packet_set(&pkt, CMD_NOTIFY, "a|b|c");
    int r4 = protocol_deserialize(&pkt, buf, sizeof(buf), f, 2) == -1;   /* quá nhiều trường */
    int r5 = protocol_deserialize(&pkt, small, sizeof(small), f, 8) == -1; /* buf quá nhỏ */

    pkt.header.payload_len = MAX_LEN + 1;
    int r6 = protocol_deserialize(&pkt, buf, sizeof(buf), f, 8) == -1;
    pkt.header.payload_len = -1;
    int r7 = protocol_deserialize(&pkt, buf, sizeof(buf), f, 8) == -1;

    /* Byte 0 giữa payload (gói độc hại) */
    memcpy(pkt.payload, "ab\0cd", 5);
    pkt.header.payload_len = 5;
    int r8 = protocol_deserialize(&pkt, buf, sizeof(buf), f, 8) == -1;

    int r9 = protocol_deserialize(NULL, buf, sizeof(buf), f, 8) == -1 &&
             protocol_deserialize(&pkt, NULL, sizeof(buf), f, 8) == -1 &&
             protocol_deserialize(&pkt, buf, sizeof(buf), NULL, 8) == -1 &&
             protocol_deserialize(&pkt, buf, sizeof(buf), f, 0) == -1;
    return r1 && r2 && r3 && r4 && r5 && r6 && r7 && r8 && r9;
}

static int test_case16_parse_uint(void) {
    int v = 0;
    return protocol_parse_uint("42", 1, 100, &v) && v == 42 &&
           protocol_parse_uint("2147483647", 1, 2147483647, &v) && v == 2147483647 &&
           protocol_parse_uint("5", 1, 6, NULL) &&
           !protocol_parse_uint("0", 1, 100, &v) &&
           !protocol_parse_uint("-1", 1, 100, &v) &&
           !protocol_parse_uint("+1", 1, 100, &v) &&
           !protocol_parse_uint(" 1", 1, 100, &v) &&
           !protocol_parse_uint("1a", 1, 100, &v) &&
           !protocol_parse_uint("", 1, 100, &v) &&
           !protocol_parse_uint(NULL, 1, 100, &v) &&
           !protocol_parse_uint("2147483648", 1, 2147483647, &v) &&
           !protocol_parse_uint("99999999999999999999", 1, 2147483647, &v) &&
           !protocol_parse_uint("7", 1, 6, &v) &&
           !protocol_parse_uint("3", 5, 1, &v);
}

static int test_case17_validate_request(void) {
    char long_name[PROTOCOL_TOKEN_MAX + 8];
    memset(long_name, 'u', PROTOCOL_TOKEN_MAX + 1);
    strcpy(long_name + PROTOCOL_TOKEN_MAX + 1, "|pw");
    char huge[MAX_LEN + 8];
    memset(huge, '1', sizeof(huge) - 1);
    huge[sizeof(huge) - 1] = '\0';

    struct { int cmd; const char *payload; int expect; } cases[] = {
        {CMD_REGISTER, "alpha|Demo1234", 1},
        {CMD_LOGIN, "alpha|Demo1234", 1},
        {CMD_LOGIN, "alpha", 0},
        {CMD_LOGIN, "alpha|", 0},
        {CMD_LOGIN, "|pw", 0},
        {CMD_LOGIN, "a|b|c", 0},
        {CMD_LOGIN, "al pha|pw", 0},
        {CMD_LOGIN, long_name, 0},
        {CMD_LOGOUT, "", 1},
        {CMD_LOGOUT, "x", 0},
        {CMD_START_GAME, "", 1},
        {CMD_CREATE_TEAM, "Blue Fleet", 1},
        {CMD_CREATE_TEAM, "", 0},
        {CMD_CREATE_TEAM, "Bl|ue", 0},
        {CMD_CREATE_TEAM, "Bl\tue", 0},
        {CMD_INVITE, "bravo", 1},
        {CMD_INVITE, "", 0},
        {CMD_KICK_MEMBER, "a b", 0},
        {CMD_JOIN_REQUEST, "1", 1},
        {CMD_JOIN_REQUEST, "0", 0},
        {CMD_JOIN_REQUEST, "-1", 0},
        {CMD_JOIN_REQUEST, "abc", 0},
        {CMD_DELETE_TEAM, "", 0},
        {CMD_CHALLENGE, "2", 1},
        {CMD_JOIN_APPROVE, "bravo|1", 1},
        {CMD_JOIN_APPROVE, "bravo|2", 0},
        {CMD_INVITE_ACCEPT, "1|0", 1},
        {CMD_INVITE_ACCEPT, "x|1", 0},
        {CMD_CHALLENGE_ACCEPT, "1|1", 1},
        {CMD_CHALLENGE_ACCEPT, "1", 0},
        {CMD_REPAIR, "100", 1},
        {CMD_REPAIR, "0", 0},
        {CMD_REPAIR, "-50", 0},
        {CMD_REPAIR, "2147483648", 0},
        {CMD_REPAIR, "", 0},
        {CMD_CHEST_ANSWER, "3|Ha Noi", 1},
        {CMD_CHEST_ANSWER, "0|A", 0},
        {CMD_CHEST_ANSWER, "-1|A", 0},
        {CMD_CHEST_ANSWER, "3|", 0},
        {CMD_CHEST_ANSWER, "3|A|B", 0},
        {CMD_BUY_ITEM, "6", 1},
        {CMD_BUY_ITEM, "0", 0},
        {CMD_BUY_ITEM, "7", 0},
        {CMD_ATTACK, "foe|2", 1},
        {CMD_ATTACK, "foe|4", 0},
        {CMD_ATTACK, "|2", 0},
        {CMD_ATTACK, "foe", 0},
        {CMD_REPAIR, huge, 0},                   /* dài hơn MAX_LEN */
        {CMD_STATE_UPDATE, "pilot|1|1|1", 0},    /* lệnh chỉ Server gửi */
        {CMD_OK, "", 0},
        {999, "", 0},
        {CMD_LOGIN, NULL, 0},
    };
    int ok = 1;
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        if (protocol_validate_request(cases[i].cmd, cases[i].payload) != cases[i].expect) {
            printf("  validate sai: cmd=%d payload=\"%.40s\" mong doi %d\n",
                   cases[i].cmd, cases[i].payload ? cases[i].payload : "(NULL)",
                   cases[i].expect);
            ok = 0;
        }
    }
    return ok;
}

/* =========================================================================
 * Hàm main chạy toàn bộ 17 ca kiểm thử
 * ========================================================================= */
int main(void) {
    printf("============================================================\n");
    printf("   KIỂM THỬ GIAO THỨC (PROTOCOL TEST - TCP LOOPBACK)\n");
    printf("============================================================\n");

    struct {
        int (*func)(void);
        const char *name;
    } cases[] = {
        {test_case1, "Ca 1: Gui lien tiep 3 goi (thu nghiem dinh goi)"},
        {test_case2, "Ca 2: Gui ngat quang 1-3 byte voi usleep (thu nghiem tach goi)"},
        {test_case3, "Ca 3: Payload rong (payload_len = 0)"},
        {test_case4, "Ca 4: Payload dai dung MAX_LEN (1024 byte)"},
        {test_case5, "Ca 5: payload_len > MAX_LEN hoac am (phai tra -1)"},
        {test_case6, "Ca 6: Ben gui dong ket noi sau 1 goi du (nhan du roi tra 0)"},
        {test_case7, "Ca 7: Ben gui dong sau khi gui 5 byte header (phai tra -1)"},
        {test_case8_packet_set_edges, "Ca 8: packet_set voi pkt NULL, payload NULL, payload > MAX_LEN"},
        {test_case9_send_packet_invalid_args, "Ca 9: send_packet voi pkt NULL, payload_len ngoai khoang, fd=-1"},
        {test_case10_send_packet_closed_peer, "Ca 10: send_packet khi peer da dong (MSG_NOSIGNAL ngan SIGPIPE)"},
        {test_case11_recv_packet_errors, "Ca 11: recv_packet NULL, fd=-1, dong giua payload / sau header"},
        {test_case12_recv_eintr_retry, "Ca 12: recv_all thu lai khi gap EINTR (SIGUSR1 khong SA_RESTART)"},
        {test_case13_command_table, "Ca 13: Bang lenh: ten <-> ma, chieu gui, cu phap"},
        {test_case14_serialize, "Ca 14: protocol_serialize ghep truong, tu choi '|' va qua MAX_LEN"},
        {test_case15_deserialize, "Ca 15: protocol_deserialize tach truong, chong tran bo dem"},
        {test_case16_parse_uint, "Ca 16: protocol_parse_uint tu choi so am, so 0, ky tu thua, tran so"},
        {test_case17_validate_request, "Ca 17: protocol_validate_request theo tung lenh"}
    };

    size_t total_tests = sizeof(cases) / sizeof(cases[0]);
    for (size_t i = 0; i < total_tests; i++) {
        check(cases[i].name, cases[i].func());
    }

    printf("============================================================\n");
    printf("Tong ket test_protocol: %d PASS, %d FAIL\n", pass_count, fail_count);
    printf("============================================================\n");

    return (fail_count > 0) ? 1 : 0;
}
