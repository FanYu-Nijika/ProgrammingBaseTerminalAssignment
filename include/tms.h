#ifndef TMS_H
#define TMS_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <windows.h>

#define TMS_TEXT_SMALL 32
#define TMS_TEXT_MEDIUM 64
#define TMS_TEXT_LARGE 128
#define TMS_PATH_CAP 1024
#define TMS_MLP_INPUT 6
#define TMS_MLP_H1 12
#define TMS_MLP_H2 6
#define TMS_MLP_OUTPUT 1
#define TMS_LOSS_CAP 256

typedef enum TmsResult {
    TMS_OK = 0,
    TMS_ERR_INVALID,
    TMS_ERR_DUPLICATE,
    TMS_ERR_NOT_FOUND,
    TMS_ERR_STOCK,
    TMS_ERR_STATE,
    TMS_ERR_PERMISSION,
    TMS_ERR_IO,
    TMS_ERR_CORRUPT,
    TMS_ERR_AUTH,
    TMS_ERR_MEMORY
} TmsResult;

typedef enum ToolState {
    TOOL_STATE_NORMAL = 0,
    TOOL_STATE_DAMAGED = 1
} ToolState;

typedef enum BorrowState {
    BORROW_ACTIVE = 0,
    BORROW_PARTIAL = 1,
    BORROW_RETURNED = 2
} BorrowState;

typedef enum UserRole {
    ROLE_NONE = 0,
    ROLE_ADMIN = 1,
    ROLE_OPERATOR = 2
} UserRole;

typedef struct TmsDate {
    int year;
    int month;
    int day;
} TmsDate;

typedef struct Tool {
    wchar_t id[TMS_TEXT_SMALL];
    wchar_t name[TMS_TEXT_MEDIUM];
    wchar_t type[TMS_TEXT_MEDIUM];
    int available;
    int borrowed;
    int damaged;
    ToolState state;
    wchar_t location[TMS_TEXT_MEDIUM];
    double unit_price;
    int safety_stock;
    int archived;
} Tool;

typedef struct BorrowRecord {
    uint64_t id;
    wchar_t tool_id[TMS_TEXT_SMALL];
    wchar_t borrower[TMS_TEXT_MEDIUM];
    TmsDate borrow_date;
    TmsDate due_date;
    TmsDate return_date;
    int quantity;
    int returned_quantity;
    int damaged_quantity;
    BorrowState state;
    wchar_t operator_name[TMS_TEXT_SMALL];
} BorrowRecord;

typedef struct User {
    wchar_t username[TMS_TEXT_SMALL];
    UserRole role;
    uint8_t salt[16];
    uint8_t password_hash[32];
    int enabled;
} User;

typedef struct ToolNode {
    Tool value;
    struct ToolNode *next;
} ToolNode;

typedef struct RecordNode {
    BorrowRecord value;
    struct RecordNode *next;
} RecordNode;

typedef struct UserNode {
    User value;
    struct UserNode *next;
} UserNode;

typedef struct TmsStats {
    int tool_kinds;
    int total_units;
    int available_units;
    int borrowed_units;
    int damaged_units;
    int low_stock_kinds;
    int active_records;
    int overdue_records;
    double total_value;
} TmsStats;

typedef struct MlpModel {
    wchar_t tool_id[TMS_TEXT_SMALL];
    double w1[TMS_MLP_H1][TMS_MLP_INPUT];
    double b1[TMS_MLP_H1];
    double w2[TMS_MLP_H2][TMS_MLP_H1];
    double b2[TMS_MLP_H2];
    double w3[TMS_MLP_H2];
    double b3;
    double input_mean[TMS_MLP_INPUT];
    double input_std[TMS_MLP_INPUT];
    double target_mean;
    double target_std;
    double losses[TMS_LOSS_CAP];
    int loss_count;
    int trained;
    int dirty;
    double gradient_error;
} MlpModel;

typedef struct AppData {
    ToolNode *tools;
    RecordNode *records;
    UserNode *users;
    uint64_t next_record_id;
    wchar_t base_dir[TMS_PATH_CAP];
    wchar_t current_user[TMS_TEXT_SMALL];
    UserRole current_role;
    MlpModel model;
    int autosave;
} AppData;

typedef struct ToolFilter {
    wchar_t id[TMS_TEXT_SMALL];
    wchar_t name[TMS_TEXT_MEDIUM];
    wchar_t type[TMS_TEXT_MEDIUM];
    int include_archived;
} ToolFilter;

typedef struct RecordFilter {
    uint64_t record_id;
    wchar_t tool_id[TMS_TEXT_SMALL];
    wchar_t borrower[TMS_TEXT_MEDIUM];
    int state;
    int overdue_only;
    int use_start_date;
    int use_end_date;
    TmsDate start_date;
    TmsDate end_date;
} RecordFilter;

typedef struct DemandForecast {
    wchar_t tool_id[TMS_TEXT_SMALL];
    double weeks[4];
    int suggested_safety_stock;
    int used_mlp;
    int sample_count;
    wchar_t message[TMS_TEXT_LARGE];
} DemandForecast;

typedef int (*ToolVisitor)(const Tool *tool, void *context);
typedef int (*RecordVisitor)(const BorrowRecord *record, void *context);

const wchar_t *tms_result_message(TmsResult result);
const wchar_t *tms_role_text(UserRole role);
const wchar_t *tms_tool_state_text(ToolState state);
const wchar_t *tms_borrow_state_text(BorrowState state);

void tms_init(AppData *app);
void tms_free(AppData *app);
TmsResult tms_set_base_dir_from_executable(AppData *app);
TmsResult tms_set_base_dir(AppData *app, const wchar_t *path);
TmsResult tms_ensure_directories(const AppData *app);

int tms_date_valid(TmsDate date);
int tms_date_compare(TmsDate a, TmsDate b);
int tms_date_is_zero(TmsDate date);
TmsDate tms_today(void);
int tms_date_parse(const wchar_t *text, TmsDate *date);
void tms_date_format(TmsDate date, wchar_t *buffer, size_t capacity);
int64_t tms_date_to_days(TmsDate date);

Tool *tms_find_tool(AppData *app, const wchar_t *id);
BorrowRecord *tms_find_record(AppData *app, uint64_t id);
User *tms_find_user(AppData *app, const wchar_t *username);
int tms_tool_matches(const Tool *tool, const ToolFilter *filter);
int tms_record_matches(const BorrowRecord *record, const RecordFilter *filter);
size_t tms_visit_tools(const AppData *app, const ToolFilter *filter,
                       ToolVisitor visitor, void *context);
size_t tms_visit_records(const AppData *app, const RecordFilter *filter,
                         RecordVisitor visitor, void *context);

TmsResult tms_add_tool(AppData *app, const Tool *tool);
TmsResult tms_update_tool(AppData *app, const wchar_t *id, const Tool *replacement);
TmsResult tms_delete_or_archive_tool(AppData *app, const wchar_t *id, int *archived);
TmsResult tms_borrow_tool(AppData *app, const wchar_t *tool_id,
                          const wchar_t *borrower, int quantity,
                          TmsDate borrow_date, TmsDate due_date,
                          uint64_t *record_id);
TmsResult tms_return_tool(AppData *app, uint64_t record_id,
                          int quantity, int damaged_quantity,
                          TmsDate return_date);
TmsResult tms_return_tool_by_tool(AppData *app, const wchar_t *tool_id,
                                  int quantity, int damaged_quantity,
                                  TmsDate return_date, uint64_t *record_id);
TmsStats tms_calculate_stats(const AppData *app);
int tms_record_is_overdue(const BorrowRecord *record, TmsDate today);
int tms_tool_borrow_count(const AppData *app, const wchar_t *tool_id);

TmsResult tms_create_user(AppData *app, const wchar_t *username,
                          const wchar_t *password, UserRole role);
TmsResult tms_set_user_enabled(AppData *app, const wchar_t *username, int enabled);
TmsResult tms_change_password(AppData *app, const wchar_t *username,
                              const wchar_t *new_password);
TmsResult tms_login(AppData *app, const wchar_t *username, const wchar_t *password);
void tms_logout(AppData *app);

TmsResult tms_save(AppData *app);
TmsResult tms_load(AppData *app, int *used_backup);
TmsResult tms_save_model(AppData *app);
TmsResult tms_load_model(AppData *app);
TmsResult tms_write_audit(const AppData *app, const wchar_t *action,
                          const wchar_t *detail);
TmsResult tms_export_tools_csv(const AppData *app, const wchar_t *path);
TmsResult tms_export_records_csv(const AppData *app, const wchar_t *path);
TmsResult tms_export_stats_csv(const AppData *app, const wchar_t *path);
TmsResult tms_seed_demo_data(AppData *app);

void tms_mlp_reset(MlpModel *model, uint32_t seed);
TmsResult tms_train_forecast_model(AppData *app, const wchar_t *tool_id,
                                   int max_epochs);
TmsResult tms_forecast_demand(AppData *app, const wchar_t *tool_id,
                              DemandForecast *forecast);
double tms_mlp_gradient_check(MlpModel *model);

int tms_run_gui(HINSTANCE instance, int show_command);

#endif
