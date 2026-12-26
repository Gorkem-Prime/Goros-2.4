#include "kernel.h"

/* GOROS Güvenlik ve Kullanıcı Yönetimi */

#define SECURITY_MAX_USERS 8
#define SECURITY_USERNAME_MAX 32

typedef struct
{
    char username[SECURITY_USERNAME_MAX];
    uint64_t password_hash;
    security_role_t role;
    int active;
} security_user_t;

static security_user_t security_users[SECURITY_MAX_USERS];
static uint32_t security_user_count = 0;

static uint32_t session_id = 0;
static uint32_t next_session_id = 1;
static char session_user[SECURITY_USERNAME_MAX];
static int session_is_admin = 0;

/* FNV-1a 64-bit özet */

uint64_t security_hash(const char* data, size_t length)
{
    uint64_t hash = 14695981039346656037ULL;

    if (data == NULL)
        return 0;

    for (size_t i = 0; i < length; i++)
    {
        hash ^= (uint8_t)data[i];
        hash *= 1099511628211ULL;
    }

    return hash;
}

static security_user_t* security_find_user(const char* username)
{
    if (username == NULL)
        return NULL;

    for (uint32_t i = 0; i < SECURITY_MAX_USERS; i++)
    {
        if (security_users[i].active && strcmp(security_users[i].username, username) == 0)
            return &security_users[i];
    }

    return NULL;
}

static int security_add_user_internal(const char* username, const char* password,
                                      security_role_t role)
{
    if (username == NULL || password == NULL ||
        username[0] == '\0' || strlen(username) >= SECURITY_USERNAME_MAX)
        return GOROS_ERR_INVALID;

    if (security_find_user(username) != NULL)
        return GOROS_ERR_EXISTS;

    if (security_user_count >= SECURITY_MAX_USERS)
        return GOROS_ERR_FULL;

    for (uint32_t i = 0; i < SECURITY_MAX_USERS; i++)
    {
        if (!security_users[i].active)
        {
            security_users[i].active = 1;
            strncpy(security_users[i].username, username, SECURITY_USERNAME_MAX - 1);
            security_users[i].username[SECURITY_USERNAME_MAX - 1] = '\0';
            security_users[i].password_hash = security_hash(password, strlen(password));
            security_users[i].role = role;
            security_user_count++;
            return GOROS_OK;
        }
    }

    return GOROS_ERR_FULL;
}

/* Güvenlik sistemini başlat */

void security_initialize(void)
{
    memset(security_users, 0, sizeof(security_users));
    security_user_count = 0;
    session_id = 0;
    next_session_id = 1;
    session_user[0] = '\0';
    session_is_admin = 0;

    /* Varsayılan hesaplar */
    security_add_user_internal("admin", "goros", SECURITY_ROLE_ADMIN);
    security_add_user_internal("user", "user", SECURITY_ROLE_USER);
}

int security_create_user(const char* username, const char* password, security_role_t role)
{
    return security_add_user_internal(username, password, role);
}

int security_authenticate(const char* username, const char* password)
{
    if (username == NULL || password == NULL)
        return 0;

    security_user_t* user = security_find_user(username);

    if (user == NULL)
        return 0;

    return user->password_hash == security_hash(password, strlen(password));
}

/* Oturum aç */

uint32_t security_open_session(const char* username, const char* password)
{
    if (!security_authenticate(username, password))
        return 0;

    security_user_t* user = security_find_user(username);

    if (user == NULL)
        return 0;

    session_id = next_session_id++;
    strncpy(session_user, user->username, SECURITY_USERNAME_MAX - 1);
    session_user[SECURITY_USERNAME_MAX - 1] = '\0';
    session_is_admin = (user->role == SECURITY_ROLE_ADMIN);

    return session_id;
}

void security_close_session(uint32_t id)
{
    if (id == 0 || id != session_id)
        return;

    session_id = 0;
    session_user[0] = '\0';
    session_is_admin = 0;
}

uint32_t security_current_session(void)
{
    return session_id;
}

const char* security_current_user(void)
{
    return (session_id != 0) ? session_user : "guest";
}

int security_is_admin(void)
{
    return (session_id != 0) && session_is_admin;
}

uint32_t security_get_user_count(void)
{
    return security_user_count;
}
