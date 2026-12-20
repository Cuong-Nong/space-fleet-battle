#ifndef SESSION_H
#define SESSION_H

#include <sys/select.h>

// Theo bài giảng mục 3.5: fd_set của select() có giới hạn FD_SETSIZE (thường 1024)
#define MAX_CLIENTS FD_SETSIZE
#define USERNAME_SESSION_MAX 32

/*
 * Cấu trúc lưu trạng thái một phiên kết nối của client trên RAM.
 * Quy ước:
 * - socket_fd = -1 khi ô trống.
 * - connected = 1 khi fd là kết nối còn sống, 0 khi ô trống.
 * - user_id = 0 nghĩa là chưa đăng nhập (id thật bắt đầu từ 1).
 * - team_id = -1 nghĩa là chưa ở trong đội nào.
 */
typedef struct {
    int socket_fd;
    int connected;
    int user_id;
    char username[USERNAME_SESSION_MAX];
    int is_logged_in;
    int team_id;
    int is_in_game;
} Session;

/*
 * [ngoài bài giảng] Mảng phiên toàn cục ánh xạ trực tiếp theo chỉ số socket fd để tra cứu O(1);
 * bài giảng mục 3.1 dùng mảng clients[] lưu danh sách fd rồi duyệt tuyến tính.
 */
extern Session sessions[MAX_CLIENTS];

/*
 * Máy trạng thái của một phiên: CONNECTED -> LOBBY -> IN_TEAM -> IN_MATCH.
 * Trạng thái được suy ra từ các trường của Session (không lưu riêng) để không bao giờ lệch nhau.
 */
typedef enum {
    STATE_CONNECTED = 0,    /* Đã kết nối, chưa đăng nhập */
    STATE_LOBBY,            /* Đã đăng nhập, chưa có đội */
    STATE_IN_TEAM,          /* Đang ở trong một đội */
    STATE_IN_MATCH          /* Đang trong trận đấu (is_in_game == 1) */
} SessionState;

/* Đặt mọi ô trong mảng sessions về trạng thái trống */
void session_init_all(void);

/* Gọi khi accept(): trả 0 nếu ok, -1 nếu fd ngoài khoảng 0..MAX_CLIENTS-1 */
int session_open(int fd);

/* Gọi khi đóng kết nối: xóa sạch ô fd */
void session_reset(int fd);

/* Trả 1 nếu fd nằm trong khoảng hợp lệ và connected == 1, ngược lại trả 0 */
int session_is_valid_fd(int fd);

/* Trả 1 nếu fd hợp lệ và is_logged_in == 1, ngược lại trả 0 */
int session_is_logged_in(int fd);

/* Trả fd đang đăng nhập với user_id tương ứng, -1 nếu không tìm thấy */
int session_find_by_user_id(int user_id);

/* Trả fd đang đăng nhập với username tương ứng, -1 nếu không tìm thấy */
int session_find_by_username(const char *name);

/* Trả trạng thái hiện tại của fd; fd không hợp lệ được coi là STATE_CONNECTED */
SessionState session_get_state(int fd);

/*
 * Middleware kiểm tra quyền trước khi server xử lý mỗi gói tin.
 * Trả 1 nếu được phép xử lý, 0 nếu từ chối. Khi từ chối, hàm tự gửi CMD_ERROR:
 * - "204 NOT LOGGED IN": chưa đăng nhập mà gọi lệnh cần đăng nhập.
 * - "207 INVALID STATE": đã đăng nhập nhưng lệnh không hợp với trạng thái hiện tại.
 */
int check_auth(int fd, int command_type);

#endif /* SESSION_H */
