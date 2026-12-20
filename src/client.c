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
#include <readline/readline.h>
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

/* Liệt kê ngắn gọn các tên lệnh hợp lệ khi người dùng gõ sai */
static void print_available_commands(void) {
    printf("Cac lenh hop le: ");
    int first = 1;
    for (size_t i = 0; i < CMD_TABLE_SIZE; i++) {
        if (CMD_TABLE[i].can_send) {
            if (!first) {
                printf(", ");
            }
            printf("%s", CMD_TABLE[i].name);
            first = 0;
        }
    }
    printf(", help, quit\n");
}

/* In bảng hướng dẫn chi tiết các lệnh và định dạng payload */
static void print_help(void) {
    printf("=== DANH SACH LENH CLIENT ===\n");
    printf("Cu phap: <TEN_LENH> [payload]\n");
    for (size_t i = 0; i < CMD_TABLE_SIZE; i++) {
        if (CMD_TABLE[i].can_send) {
            printf("  %-18s : %s\n", CMD_TABLE[i].name, CMD_TABLE[i].payload_fmt);
        }
    }
    printf("  %-18s : Hien thi huong dan nay\n", "HELP");
    printf("  %-18s : Thoat chuong trinh\n", "QUIT");
    printf("=============================\n");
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

/* Forward whole packets. Only the main thread touches Readline or stdout. */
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
            print_available_commands();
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
        }
    }
}

static void on_line(char *line) {
    submit(line);
    free(line);
    if (done) rl_callback_handler_remove();
}

static void show_packet(const Packet *packet) {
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
    puts("HELP: danh sach lenh | QUIT: thoat");
    if (tty) {
        rl_bind_key('\t', rl_insert);
        rl_callback_handler_install("> ", on_line);
    } else {
        setbuf(stdin, NULL);
    }
    struct pollfd fds[] = {{events[0], POLLIN, 0}, {STDIN_FILENO, POLLIN, 0}};
    while (!done) {
        if (poll(fds, 2, -1) < 0) {
            if (errno == EINTR) continue;
            perror("poll");
            result = 1;
            break;
        }
        if (fds[0].revents) {
            Packet packet;
            if (tty) rl_clear_visible_line();
            if (recv(events[0], &packet, sizeof packet, 0) <= 0) {
                puts("Server da dong ket noi.");
                break;
            }
            show_packet(&packet);
            if (tty) {
                rl_on_new_line();
                rl_redisplay();
            }
        }
        if (fds[1].revents) {
            if (tty) {
                rl_callback_read_char();
            } else {
                char *line = NULL;
                size_t size = 0;
                if (getline(&line, &size, stdin) < 0) done = 1;
                else submit(line);
                free(line);
            }
        }
    }
    if (tty && !done) rl_callback_handler_remove();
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
