#include "protocol.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
#include <errno.h>
#include <sys/types.h>
#include <sys/socket.h>
#include <poll.h>
#include <signal.h>
#include <pthread.h>
#include <termios.h>
#include <netinet/in.h>
#include <arpa/inet.h>

/*
 * Bảng tên lệnh, cú pháp payload và kiểm tra cú pháp nằm trong protocol.c
 * (protocol_cmd_from_name, protocol_cmd_usage, protocol_validate_request)
 * để Client và Server dùng chung một quy tắc.
 */

typedef enum { AUTH, LOBBY, TEAM, MATCH } Screen;
static Screen screen;
static const char *const titles[] = {"TAI KHOAN", "SANH", "DOI", "TRAN DAU"};

static int visible(int cmd) {
    if (screen == AUTH) return cmd == CMD_LOGIN || cmd == CMD_REGISTER;
    if (screen == MATCH) return cmd >= CMD_CHEST_ANSWER && cmd <= CMD_REPAIR;
    switch (cmd) {
        case CMD_LOGOUT: case CMD_LIST_TEAMS: case CMD_LIST_MEMBERS:
            return 1;
        case CMD_CREATE_TEAM: case CMD_JOIN_REQUEST: case CMD_INVITE_ACCEPT:
            return screen == LOBBY;
        default:
            return screen == TEAM && cmd >= CMD_DELETE_TEAM && cmd <= CMD_START_GAME;
    }
}

static void print_help(void) {
    printf("=== %s ===\n", titles[screen]);
    for (int cmd = CMD_REGISTER; cmd <= CMD_ERROR; ++cmd) {
        if (protocol_is_client_cmd(cmd) && visible(cmd))
            printf("  %-18s %s\n", protocol_cmd_name(cmd), protocol_cmd_usage(cmd));
    }
    if (screen == MATCH) {
        puts("BUY_ITEM: 1 dan 30mm, 2 laze, 3 nguon laze, 4 ten lua, 5/6 giap");
        puts("ATTACK: 1 phao 30mm, 2 laze, 3 ten lua");
    }
    puts("HELP: xem menu | QUIT: thoat");
}

/* OK/ERROR replies carry no request ID. Match them in TCP order. */
typedef struct {
    int cmd;
    int accepted;
} Request;
#define QUEUE_SIZE 64
static Request requests[QUEUE_SIZE];
static size_t head, pending;

static void update_screen(const Packet *packet) {
    Screen previous = screen;
    int cmd = packet->header.command_type;
    const char *text = packet->payload;
    if ((cmd == CMD_OK || cmd == CMD_ERROR) && pending) {
        Request req = requests[head];
        head = (head + 1) % QUEUE_SIZE;
        --pending;
        if (cmd == CMD_ERROR) return;
        switch (req.cmd) {
            case CMD_LOGIN: case CMD_DELETE_TEAM: case CMD_LEAVE_TEAM:
                screen = LOBBY;
                break;
            case CMD_LOGOUT: screen = AUTH; break;
            case CMD_CREATE_TEAM: screen = TEAM; break;
            case CMD_INVITE_ACCEPT: if (req.accepted) screen = TEAM; break;
            case CMD_CHALLENGE_ACCEPT: if (req.accepted) screen = MATCH; break;
            case CMD_START_GAME: screen = MATCH; break;
        }
    } else if (cmd == CMD_NOTIFY) {
        if (!strncmp(text, "JOIN_APPROVED|", 14)) screen = TEAM;
        else if (!strcmp(text, "KICKED") || !strcmp(text, "TEAM_DELETED")) screen = LOBBY;
        else if (!strncmp(text, "MATCH_START", 11)) screen = MATCH;
    } else if (cmd == CMD_GAME_OVER) screen = TEAM;
    else if (cmd == CMD_STATE_UPDATE || cmd == CMD_BROADCAST_CHEST) screen = MATCH;
    if (screen != previous) print_help();
}

/* Tạo socket TCP và kết nối tới server theo IP và port */
static int connect_to_server(const char *ip, int port) {
    int sock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (sock < 0) {
        perror("Loi tao socket");
        return -1;
    }

    struct sockaddr_in server_addr;
    memset(&server_addr, 0, sizeof(server_addr));
    server_addr.sin_family = AF_INET;
    server_addr.sin_port = htons((uint16_t)port);

    if (inet_pton(AF_INET, ip, &server_addr.sin_addr) <= 0) {
        fprintf(stderr, "Dia chi IP khong hop le: %s\n", ip);
        close(sock);
        return -1;
    }

    if (connect(sock, (struct sockaddr *)&server_addr, sizeof(server_addr)) < 0) {
        perror("Ket noi toi server that bai");
        close(sock);
        return -1;
    }

    return sock;
}

typedef struct {
    int server;
    int events;
    int status; /* Kết quả recv_packet cuối cùng: 0 server đóng bình thường, -1 lỗi */
} Receiver;

/*
 * Luồng recv: nhận liên tục từng gói hoàn chỉnh từ server (phản hồi + broadcast)
 * rồi chuyển cho luồng chính qua socketpair. Chỉ luồng chính đọc stdin và in ra màn hình,
 * nên việc nhận không bao giờ chặn dòng lệnh đang gõ.
 */
static void *receive_packets(void *arg) {
    Receiver *rx = arg;
    Packet packet = {0};
    int ret;
    while ((ret = recv_packet(rx->server, &packet)) > 0) {
        if (send(rx->events, &packet, sizeof packet, 0) < 0) {
            ret = 1; /* Luồng chính đã dừng trước: không phải lỗi mạng */
            break;
        }
    }
    rx->status = ret;
    shutdown(rx->events, SHUT_WR);
    return NULL;
}

static int server_fd;
static int done;
static int result;

static void submit(char *line) {
    if (!line) {
        done = 1;
        return;
    }
    char *name = strtok(line, " \t\r\n");
    if (!name) return;
    char *payload = strtok(NULL, "\r\n");
    if (!payload) payload = "";
    payload += strspn(payload, " \t");
    if (!strcasecmp(name, "quit")) {
        done = 1;
    } else if (!strcasecmp(name, "help")) {
        print_help();
    } else {
        int cmd = protocol_cmd_from_name(name);
        if (cmd < 0) {
            printf("Lenh khong ton tai: %s\n", name);
            print_help();
            return;
        }
        if (strlen(payload) > MAX_LEN) {
            puts("Du lieu qua dai.");
            return;
        }
        if (!protocol_validate_request(cmd, payload)) {
            printf("Sai cu phap. Cu phap: %s %s\n", protocol_cmd_name(cmd),
                   protocol_cmd_usage(cmd));
            return;
        }
        if (pending == QUEUE_SIZE) {
            puts("Vui long cho phan hoi tu server.");
            return;
        }
        Packet packet;
        packet_set(&packet, cmd, payload);
        if (send_packet(server_fd, &packet) < 0) {
            puts("Khong gui duoc lenh: mat ket noi toi server.");
            done = result = 1;
        } else {
            const char *sep = strchr(payload, '|');
            requests[(head + pending) % QUEUE_SIZE] =
                (Request){cmd, sep && !strcmp(sep + 1, "1")};
            ++pending;
        }
    }
}

static volatile sig_atomic_t interrupted;

static void stop_input(int sig) {
    interrupted = sig;
}

typedef struct {
    char line[MAX_LEN + 64];
    size_t len;
    int overflow;
} Input;

static void prompt(const Input *input) {
    printf("\r\033[2K> %s", input->line);
}

static void input_byte(Input *input, unsigned char c, int tty) {
    if (c == '\n' || (tty && c == '\r')) {
        if (tty) putchar('\n');
        if (input->overflow) puts("Dong lenh qua dai.");
        else submit(input->line);
        *input = (Input){0};
        if (tty && !done) prompt(input);
    } else if (tty && c == 4 && !input->len) {
        done = 1;
    } else if (tty && c == 21) {
        *input = (Input){0};
        prompt(input);
    } else if (tty && (c == 127 || c == 8)) {
        if (input->len) {
            do {
                --input->len;
            } while (input->len && (input->line[input->len] & 0xc0) == 0x80);
            input->line[input->len] = '\0';
            prompt(input);
        }
    } else if (c >= 32 || c == '\t') {
        if (input->len + 1 >= sizeof input->line) input->overflow = 1;
        else {
            input->line[input->len++] = c;
            if (tty) putchar(c);
        }
    }
}

/*
 * Hiển thị gói CMD_STATE_UPDATE theo 3 dạng:
 * - 11 trường (server thật, protocol.h):
 *   username|hp|armor|coin|team_id|is_dead|ammo30|laser_shots|missiles|armor1|armor2
 * - 7 trường (mở rộng, test_client.py): username|hp|armor1|coin|armor2|weapons|targets
 * - 4 trường (cũ, test_client.py):      username|hp|armor|coin
 */
static int show_state(const char *payload) {
    char copy[MAX_LEN + 1];
    strcpy(copy, payload);
    char *fields[11] = {copy};
    size_t count = 1;
    for (char *p = copy; *p; ++p) {
        if (*p == '|') {
            if (count == 11) return 0;
            *p = '\0';
            fields[count++] = p + 1;
        } else if ((unsigned char)*p < 32 || *p == 127) {
            return 0;
        }
    }
    if ((count != 4 && count != 7 && count != 11) || !fields[0][0]) return 0;
    size_t num_end = (count == 4) ? 3u : (count == 7 ? 4u : 10u);
    for (size_t i = 1; i <= num_end; ++i) {
        if (!*fields[i] || fields[i][strspn(fields[i], "0123456789")]) return 0;
    }
    if (count == 11) {
        if (strcmp(fields[5], "0") != 0 && strcmp(fields[5], "1") != 0) return 0;
        const char *status = strcmp(fields[5], "0") == 0 ? "SONG" : "CHET";
        printf("[TRAN DAU] %-16s (Doi %s, %s) | HP:%-4s | Giap:%s (%s+%s) | Coin:%s | 30mm:%s Laze:%s TenLua:%s\n",
               fields[0], fields[4], status, fields[1],
               fields[2], fields[9], fields[10], fields[3],
               fields[6], fields[7], fields[8]);
        return 1;
    }
    puts("=== CHIEN TRUONG ===");
    printf("%-20s | %-6s | %-9s | %-6s | %s\n",
           "Phi cong", "HP", count == 4 ? "Tong giap" : "Giap 1", "Giap 2", "Coin");
    printf("%-20s | %-6s | %-9s | %-6s | %s\n",
           fields[0], fields[1], fields[2], count == 4 ? "-" : fields[4], fields[3]);
    if (count == 7) {
        printf("Vu khi / Dan: %s\n", *fields[5] ? fields[5] : "-");
        printf("Muc tieu dich: %s\n", *fields[6] ? fields[6] : "-");
    }
    return 1;
}

static int chest_reward_coin(const char *type) {
    if (strcasecmp(type, "VANG") == 0 || strcasecmp(type, "GOLD") == 0) return 2000;
    if (strcasecmp(type, "BAC") == 0 || strcasecmp(type, "SILVER") == 0) return 500;
    if (strcasecmp(type, "DONG") == 0 || strcasecmp(type, "BRONZE") == 0 ||
        strcasecmp(type, "COPPER") == 0) return 100;
    return 0;
}

/*
 * Hiển thị gói CMD_BROADCAST_CHEST ("chest_id|type_name|question") gọn gàng:
 * 1 dòng tiêu đề [Ruong <id> - <loai> (<coin> Coin)] <cau hoi>,
 * nếu có phương án trắc nghiệm phân tách bằng "; " thì xuống dòng thụt lề từng đáp án,
 * và in dòng hướng dẫn cú pháp CHEST_ANSWER ngay bên dưới.
 */
static int show_chest(const char *payload) {
    const char *sep1 = strchr(payload, '|');
    if (sep1 == NULL || sep1 == payload) return 0;
    const char *sep2 = strchr(sep1 + 1, '|');
    if (sep2 == NULL || sep2 == sep1 + 1 || sep2[1] == '\0') return 0;

    size_t id_len = (size_t)(sep1 - payload);
    size_t type_len = (size_t)(sep2 - sep1 - 1);
    if (id_len >= 32 || type_len >= 32) return 0;

    char id[32];
    char type[32];
    memcpy(id, payload, id_len);
    id[id_len] = '\0';
    memcpy(type, sep1 + 1, type_len);
    type[type_len] = '\0';

    int coin = chest_reward_coin(type);
    const char *question = sep2 + 1;
    const char *opt = strstr(question, "; ");
    if (opt != NULL) {
        if (coin > 0) {
            printf("[Ruong %s - %s (%d Coin)] %.*s\n",
                   id, type, coin, (int)(opt - question), question);
        } else {
            printf("[Ruong %s - %s] %.*s\n",
                   id, type, (int)(opt - question), question);
        }
        const char *cur = opt + 2;
        while (*cur != '\0') {
            while (*cur == ' ') cur++;
            const char *next = strstr(cur, "; ");
            if (next != NULL) {
                printf("  %.*s\n", (int)(next - cur), cur);
                cur = next + 2;
            } else {
                if (*cur != '\0') printf("  %s\n", cur);
                break;
            }
        }
        printf("  -> go: CHEST_ANSWER %s|<A/B/C/D>\n", id);
    } else {
        if (coin > 0) {
            printf("[Ruong %s - %s (%d Coin)] %s\n", id, type, coin, question);
        } else {
            printf("[Ruong %s - %s] %s\n", id, type, question);
        }
        printf("  -> go: CHEST_ANSWER %s|<dap_an>\n", id);
    }
    return 1;
}

static void show_packet(const Packet *packet) {
    update_screen(packet);
    if (packet->header.command_type == CMD_STATE_UPDATE) {
        if (!show_state(packet->payload)) puts("STATE_UPDATE khong hop le.");
        return;
    }
    if (packet->header.command_type == CMD_BROADCAST_CHEST) {
        if (show_chest(packet->payload)) return;
    }
    const char *name = protocol_cmd_name(packet->header.command_type);
    printf("[SERVER] %s %s\n", name ? name : "UNKNOWN", packet->payload);
}

static int run_client(int sock) {
    int events[2];
    if (socketpair(AF_UNIX, SOCK_SEQPACKET, 0, events) < 0) {
        perror("socketpair");
        return 1;
    }
    server_fd = sock;
    signal(SIGPIPE, SIG_IGN);
    Receiver rx = {sock, events[1], 1};
    int lost = 0;
    pthread_t thread;
    int err = pthread_create(&thread, NULL, receive_packets, &rx);
    if (err) {
        fprintf(stderr, "pthread_create: %s\n", strerror(err));
        close(events[0]);
        close(events[1]);
        return 1;
    }

    int tty = isatty(STDIN_FILENO);
    setbuf(stdout, NULL);
    print_help();
    struct termios saved;
    Input input = {0};
    if (tty) {
        struct sigaction action = {.sa_handler = stop_input};
        sigemptyset(&action.sa_mask);
        sigaction(SIGINT, &action, NULL);
        sigaction(SIGTERM, &action, NULL);
        sigaction(SIGHUP, &action, NULL);
        if (tcgetattr(STDIN_FILENO, &saved) < 0) {
            perror("tcgetattr");
            result = 1;
            goto cleanup;
        }
        struct termios mode = saved;
        mode.c_lflag &= ~(ICANON | ECHO);
        mode.c_cc[VMIN] = 1;
        mode.c_cc[VTIME] = 0;
        if (tcsetattr(STDIN_FILENO, TCSANOW, &mode) < 0) {
            perror("tcsetattr");
            result = 1;
            goto cleanup;
        }
        prompt(&input);
    }
    struct pollfd fds[] = {{events[0], POLLIN, 0}, {STDIN_FILENO, POLLIN, 0}};
    while (!done && !interrupted) {
        if (poll(fds, 2, 250) < 0) {
            if (errno == EINTR) continue;
            perror("poll");
            result = 1;
            break;
        }
        if (fds[0].revents) {
            Packet packet;
            if (tty) printf("\r\033[2K");
            if (recv(events[0], &packet, sizeof packet, 0) <= 0) {
                lost = 1; /* Luồng recv đã dừng: server đóng hoặc lỗi mạng */
                break;
            }
            show_packet(&packet);
            if (tty) prompt(&input);
        }
        if (fds[1].revents) {
            unsigned char c;
            ssize_t n = read(STDIN_FILENO, &c, 1);
            if (n == 1) input_byte(&input, c, tty);
            else if (n == 0 || errno != EINTR) {
                if (input.len && !input.overflow) submit(input.line);
                break;
            }
        }
    }
    if (tty) tcsetattr(STDIN_FILENO, TCSANOW, &saved);
cleanup:
    shutdown(sock, SHUT_RDWR);
    shutdown(events[0], SHUT_RDWR);
    pthread_join(thread, NULL);
    close(events[0]);
    close(events[1]);
    if (lost) {
        /* In sau khi đã trả terminal về chế độ thường và luồng recv đã kết thúc */
        if (rx.status == 0) {
            puts("Server da dong ket noi. Client thoat.");
        } else {
            puts("Mat ket noi toi server (loi mang hoac goi tin khong hop le). Client thoat.");
            result = 1;
        }
    }
    return result;
}

int main(int argc, char *argv[]) {
    if (argc != 3) {
        fprintf(stderr, "Cach dung: %s <IP> <port>\n", argv[0]);
        return 1;
    }

    const char *server_ip = argv[1];
    int port = atoi(argv[2]);
    if (port <= 0 || port > 65535) {
        fprintf(stderr, "Cong (port) khong hop le: %s\n", argv[2]);
        return 1;
    }

    int sock = connect_to_server(server_ip, port);
    if (sock < 0) {
        return 1;
    }

    int status = run_client(sock);
    close(sock);
    return status;
}
