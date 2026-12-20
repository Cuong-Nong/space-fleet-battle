#ifndef AUTH_H
#define AUTH_H

/* Đường dẫn mặc định tới file lưu danh sách tài khoản */
#define USERS_FILE "users.txt"

/* Giới hạn độ dài hợp lệ của username và password */
#define USERNAME_MIN 3
#define USERNAME_MAX 20
#define PASSWORD_MIN 4
#define PASSWORD_MAX 32

/*
 * Quy ước định dạng file users.txt:
 * - Theo bài giảng mục 4.3 & bài tập 3.2: xác thực người dùng đối chiếu với file cơ sở dữ liệu text.
 * - Mỗi dòng lưu một tài khoản theo dạng: user_id|username|password
 * - user_id là số nguyên dương, tăng dần bắt đầu từ 1.
 */
typedef struct {
    int user_id;
    char username[USERNAME_MAX + 1];
    char password[PASSWORD_MAX + 1];
} User;

/* Đổi đường dẫn file users.txt (dùng cho kiểm thử unit test) */
void auth_set_users_file(const char *path);

/* Kiểm tra username hợp lệ: trả 1 nếu hợp lệ, 0 nếu không */
int auth_validate_username(const char *s);

/* Kiểm tra password hợp lệ: trả 1 nếu hợp lệ, 0 nếu không */
int auth_validate_password(const char *s);

/* Tìm user theo username trong file: 1 nếu tìm thấy, 0 nếu không, -1 nếu lỗi file */
int auth_find_user(const char *username, User *out);

/* Thêm user mới vào file và trả user_id qua new_id: 0 nếu ok, -1 nếu lỗi */
int auth_add_user(const char *username, const char *password, int *new_id);

/* Xử lý lõi đăng ký từ payload "username|password": trả mã phản hồi RC_* */
int auth_register_core(const char *payload, int *new_id);

/* Xử lý lõi đăng nhập từ payload "username|password": trả mã phản hồi RC_* */
int auth_login_core(const char *payload, User *out);

/* Xử lý lệnh CMD_REGISTER từ client fd */
void handle_register(int fd, char *payload);

/* Xử lý lệnh CMD_LOGIN từ client fd */
void handle_login(int fd, char *payload);

/* Xử lý lệnh CMD_LOGOUT từ client fd */
void handle_logout(int fd);

#endif /* AUTH_H */
