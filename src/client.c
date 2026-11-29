#include "protocol.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
#include <errno.h>
#include <sys/types.h>
#include <sys/socket.h>
#include <sys/select.h>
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

    /* Tắt bộ đệm của stdin để fgets không giữ dữ liệu ngầm khiến select() bỏ sót */
    setvbuf(stdin, NULL, _IONBF, 0);

    printf("Da ket noi toi %s:%d. Go \"help\" de xem lenh, \"quit\" de thoat.\n",
           server_ip, port);

    fd_set fdread;
    char line[MAX_LEN + 128];
    int exit_code = 0;

    while (1) {
        /* Phải khởi tạo lại fd_set trước mỗi lần gọi select() */
        FD_ZERO(&fdread);
        FD_SET(STDIN_FILENO, &fdread);
        FD_SET(sock, &fdread);

        int max_fd = (sock > STDIN_FILENO) ? sock : STDIN_FILENO;
        int ret = select(max_fd + 1, &fdread, NULL, NULL, NULL);

        if (ret < 0) {
            if (errno == EINTR) {
                continue;
            }
            perror("Loi select");
            exit_code = 1;
            break;
        }

        /* 1. Xử lý dữ liệu nhập từ bàn phím (STDIN) */
        if (FD_ISSET(STDIN_FILENO, &fdread)) {
            if (fgets(line, sizeof(line), stdin) == NULL) {
                /* EOF (Ctrl+D) */
                printf("Dong ket noi.\n");
                break;
            }

            /* Xóa ký tự xuống dòng */
            line[strcspn(line, "\r\n")] = '\0';

            /* Bỏ qua khoảng trắng đầu dòng */
            char *p = line;
            while (*p == ' ' || *p == '\t') {
                p++;
            }
            if (*p == '\0') {
                continue;
            }

            /* Tách từ đầu tiên làm tên lệnh, phần sau khoảng trắng đầu tiên là payload */
            char *cmd_str = p;
            char *space = p;
            while (*space != '\0' && *space != ' ' && *space != '\t') {
                space++;
            }

            const char *payload = "";
            if (*space != '\0') {
                *space = '\0';
                payload = space + 1;
            }

            if (strcasecmp(cmd_str, "quit") == 0) {
                printf("Thoat chuong trinh.\n");
                break;
            }
            if (strcasecmp(cmd_str, "help") == 0) {
                print_help();
                continue;
            }

            int cmd_type = find_cmd_by_name(cmd_str);
            if (cmd_type < 0) {
                printf("Lenh khong hop le: %s\n", cmd_str);
                print_available_commands();
                continue;
            }

            Packet pkt;
            packet_set(&pkt, cmd_type, payload);
            if (send_packet(sock, &pkt) < 0) {
                printf("Mat ket noi voi server khi gui du lieu.\n");
                exit_code = 1;
                break;
            }
        }

        /* 2. Xử lý dữ liệu nhận được từ Server (socket) */
        if (FD_ISSET(sock, &fdread)) {
            Packet resp;
            int r = recv_packet(sock, &resp);
            if (r <= 0) {
                printf("Server da dong ket noi\n");
                break;
            }

            const char *cmd_name = find_name_by_cmd(resp.header.command_type);
            if (cmd_name != NULL) {
                printf("[SERVER] %s %s\n", cmd_name, resp.payload);
            } else {
                printf("[SERVER] %d %s\n", resp.header.command_type, resp.payload);
            }
            fflush(stdout);
        }
    }

    close(sock);
    return exit_code;
}
