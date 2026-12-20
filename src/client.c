#include "protocol.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
#include <errno.h>
#include <limits.h>
#include <sys/types.h>
#include <sys/socket.h>
#include <poll.h>
#include <signal.h>
#include <pthread.h>
#include <termios.h>
#include <netinet/in.h>
#include <arpa/inet.h>

/*
 * Bảng ánh xạ giữa tên lệnh (dạng text) và CommandType.
 * Dùng chung cho cả việc tra từ tên -> mã lệnh (khi gửi)
 * và tra ngược từ mã lệnh -> tên (khi nhận từ server).
 */
typedef struct {
    const char *name;
    int cmd;
    const char *payload_fmt; /* Mô tả định dạng payload cho lệnh help */
    int can_send;            /* 1: Client được phép gõ gửi; 0: Chỉ nhận từ Server */
} CommandEntry;

static const CommandEntry CMD_TABLE[] = {
    /* Lệnh Client -> Server */
    {"REGISTER",         CMD_REGISTER,         "username|password",              1},
    {"LOGIN",            CMD_LOGIN,            "username|password",              1},
    {"LOGOUT",           CMD_LOGOUT,           "(rong)",                         1},
    {"CREATE_TEAM",      CMD_CREATE_TEAM,      "team_name",                      1},
    {"DELETE_TEAM",      CMD_DELETE_TEAM,      "team_id",                        1},
    {"LIST_TEAMS",       CMD_LIST_TEAMS,       "(rong)",                         1},
    {"LIST_MEMBERS",     CMD_LIST_MEMBERS,     "team_id",                        1},
    {"JOIN_REQUEST",     CMD_JOIN_REQUEST,     "team_id",                        1},
    {"JOIN_APPROVE",     CMD_JOIN_APPROVE,     "username|1_hoac_0",              1},
    {"INVITE",           CMD_INVITE,           "username",                       1},
    {"INVITE_ACCEPT",    CMD_INVITE_ACCEPT,    "team_id|1_hoac_0",               1},
    {"LEAVE_TEAM",       CMD_LEAVE_TEAM,       "(rong)",                         1},
    {"KICK_MEMBER",      CMD_KICK_MEMBER,      "username",                       1},
    {"CHALLENGE",        CMD_CHALLENGE,        "target_team_id",                 1},
    {"CHALLENGE_ACCEPT", CMD_CHALLENGE_ACCEPT, "challenger_team_id|1_hoac_0",    1},
    {"START_GAME",       CMD_START_GAME,       "(rong)",                         1},
    {"CHEST_ANSWER",     CMD_CHEST_ANSWER,     "chest_id|dap_an",                1},
    {"BUY_ITEM",         CMD_BUY_ITEM,         "item_code (1..6)",               1},
    {"ATTACK",           CMD_ATTACK,           "target_username|weapon_code (1..3)", 1},
    {"REPAIR",           CMD_REPAIR,           "hp_amount",                      1},

    /* Lệnh Server -> Client (dùng để tra ngược tên khi hiển thị) */
    {"BROADCAST_CHEST",  CMD_BROADCAST_CHEST,  "",                               0},
    {"STATE_UPDATE",     CMD_STATE_UPDATE,     "",                               0},
    {"GAME_OVER",        CMD_GAME_OVER,        "",                               0},
    {"NOTIFY",           CMD_NOTIFY,           "",                               0},
    {"OK",               CMD_OK,               "",                               0},
    {"ERROR",            CMD_ERROR,            "",                               0}
};

#define CMD_TABLE_SIZE (sizeof(CMD_TABLE) / sizeof(CMD_TABLE[0]))

/* Tra CommandType theo tên lệnh (không phân biệt hoa thường), trả về -1 nếu không có */
static int find_cmd_by_name(const char *name) {
    for (size_t i = 0; i < CMD_TABLE_SIZE; i++) {
        if (CMD_TABLE[i].can_send && strcasecmp(CMD_TABLE[i].name, name) == 0) {
            return CMD_TABLE[i].cmd;
        }
    }
    return -1;
}

/* Tra ngược tên lệnh theo CommandType, trả về NULL nếu không tìm thấy */
static const char *find_name_by_cmd(int cmd) {
    for (size_t i = 0; i < CMD_TABLE_SIZE; i++) {
        if (CMD_TABLE[i].cmd == cmd) {
            return CMD_TABLE[i].name;
        }
    }
    return NULL;
}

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
    for (size_t i = 0; i < CMD_TABLE_SIZE; ++i) {
        const CommandEntry *entry = &CMD_TABLE[i];
        if (entry->can_send && visible(entry->cmd))
            printf("  %-18s %s\n", entry->name, entry->payload_fmt);
    }
    if (screen == MATCH) {
        puts("BUY_ITEM: 1 dan 30mm, 2 laze, 3 nguon laze, 4 ten lua, 5/6 giap");
        puts("ATTACK: 1 phao 30mm, 2 laze, 3 ten lua");
    }
    puts("HELP: xem menu | QUIT: thoat");
}

static int digits(const char *text, size_t len) {
    if (!len || len > 10 || strspn(text, "0123456789") != len) return 0;
    long n = strtol(text, NULL, 10);
    return n > 0 && n <= INT_MAX;
}

static int valid_args(int cmd, const char *arg) {
    const char *sep = strchr(arg, '|');
    if (sep && (sep == arg || !sep[1] || strchr(sep + 1, '|'))) return 0;
    const char *value = sep ? sep + 1 : NULL;
    switch (cmd) {
        case CMD_REGISTER: case CMD_LOGIN:
            return sep != NULL;
        case CMD_CREATE_TEAM: case CMD_KICK_MEMBER: case CMD_INVITE:
            return *arg && !sep;
        case CMD_LIST_MEMBERS: case CMD_JOIN_REQUEST: case CMD_DELETE_TEAM:
        case CMD_CHALLENGE: case CMD_REPAIR:
            return !sep && digits(arg, strlen(arg));
        case CMD_JOIN_APPROVE: case CMD_INVITE_ACCEPT: case CMD_CHALLENGE_ACCEPT:
            return sep && (cmd == CMD_JOIN_APPROVE || digits(arg, sep - arg)) &&
                   (!strcmp(value, "0") || !strcmp(value, "1"));
        case CMD_BUY_ITEM:
            return strlen(arg) == 1 && *arg >= '1' && *arg <= '6';
        case CMD_ATTACK:
            return sep && !value[1] && *value >= '1' && *value <= '3';
        case CMD_CHEST_ANSWER:
            return sep && digits(arg, sep - arg);
        default:
            return !*arg;
    }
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
} Receiver;

/* Forward whole packets. Only the main thread touches terminal input or stdout. */
static void *receive_packets(void *arg) {
    Receiver *rx = arg;
    Packet packet = {0};
    while (recv_packet(rx->server, &packet) > 0) {
        if (send(rx->events, &packet, sizeof packet, 0) < 0)
            break;
    }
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
        int cmd = find_cmd_by_name(name);
        if (cmd < 0) {
            print_help();
            return;
        }
        if (!valid_args(cmd, payload)) {
            for (size_t i = 0; i < CMD_TABLE_SIZE; ++i)
                if (CMD_TABLE[i].cmd == cmd)
                    printf("Cu phap: %s %s\n", name, CMD_TABLE[i].payload_fmt);
            return;
        }
        if (pending == QUEUE_SIZE) {
            puts("Vui long cho phan hoi tu server.");
            return;
        }
        if (strlen(payload) > MAX_LEN) {
            puts("Du lieu qua dai.");
            return;
        }
        Packet packet;
        packet_set(&packet, cmd, payload);
        if (send_packet(server_fd, &packet) < 0) {
            perror("send_packet");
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

/* A legacy update is one player, with aggregate armor. An extended
 * update describes the recipient and lists opposing targets. */
static int show_state(const char *payload) {
    char copy[MAX_LEN + 1];
    strcpy(copy, payload);
    char *fields[7] = {copy};
    size_t count = 1;
    for (char *p = copy; *p; ++p) {
        if (*p == '|') {
            if (count == 7) return 0;
            *p = '\0';
            fields[count++] = p + 1;
        } else if ((unsigned char)*p < 32 || *p == 127) {
            return 0;
        }
    }
    if ((count != 4 && count != 7) || !fields[0][0]) return 0;
    for (size_t i = 1; i <= (count == 4 ? 3u : 4u); ++i) {
        if (!*fields[i] || fields[i][strspn(fields[i], "0123456789")]) return 0;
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

static void show_packet(const Packet *packet) {
    update_screen(packet);
    if (packet->header.command_type == CMD_STATE_UPDATE) {
        if (!show_state(packet->payload)) puts("STATE_UPDATE khong hop le.");
        return;
    }
    const char *name = find_name_by_cmd(packet->header.command_type);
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
    Receiver rx = {sock, events[1]};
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
                puts("Server da dong ket noi.");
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
