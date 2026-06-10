#include "tms.h"

#include <bcrypt.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <io.h>
#include <math.h>
#include <shlwapi.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <wchar.h>
#include <wctype.h>

#define TMS_DB_VERSION 1U
#define TMS_MODEL_VERSION 1U
#define TMS_PBKDF2_ITERATIONS 120000ULL

typedef struct StateHeader {
    char magic[8];
    uint32_t version;
    uint32_t tool_count;
    uint32_t record_count;
    uint32_t user_count;
    uint64_t next_record_id;
    uint32_t payload_size;
    uint32_t crc32;
} StateHeader;

typedef struct ModelHeader {
    char magic[8];
    uint32_t version;
    uint32_t payload_size;
    uint32_t crc32;
} ModelHeader;

static int text_empty(const wchar_t *text)
{
    return text == NULL || text[0] == L'\0';
}

static void copy_text(wchar_t *destination, size_t capacity, const wchar_t *source)
{
    if (capacity == 0) {
        return;
    }
    if (source == NULL) {
        destination[0] = L'\0';
        return;
    }
    wcsncpy(destination, source, capacity - 1);
    destination[capacity - 1] = L'\0';
}

static int contains_text_ci(const wchar_t *text, const wchar_t *needle)
{
    size_t text_len;
    size_t needle_len;
    size_t i;
    size_t j;

    if (text_empty(needle)) {
        return 1;
    }
    if (text == NULL) {
        return 0;
    }
    text_len = wcslen(text);
    needle_len = wcslen(needle);
    if (needle_len > text_len) {
        return 0;
    }
    for (i = 0; i + needle_len <= text_len; ++i) {
        for (j = 0; j < needle_len; ++j) {
            if (towlower(text[i + j]) != towlower(needle[j])) {
                break;
            }
        }
        if (j == needle_len) {
            return 1;
        }
    }
    return 0;
}

static uint32_t crc32_bytes(const uint8_t *data, size_t length)
{
    uint32_t crc = 0xFFFFFFFFU;
    size_t i;
    int bit;

    for (i = 0; i < length; ++i) {
        crc ^= data[i];
        for (bit = 0; bit < 8; ++bit) {
            crc = (crc >> 1) ^ (0xEDB88320U & (uint32_t)-(int)(crc & 1U));
        }
    }
    return ~crc;
}

static void make_path(const AppData *app, const wchar_t *relative,
                      wchar_t *path, size_t capacity)
{
    _snwprintf(path, capacity, L"%ls\\%ls", app->base_dir, relative);
    path[capacity - 1] = L'\0';
}

static TmsResult ensure_directory(const wchar_t *path)
{
    if (CreateDirectoryW(path, NULL) || GetLastError() == ERROR_ALREADY_EXISTS) {
        return TMS_OK;
    }
    return TMS_ERR_IO;
}

static size_t count_tools(const AppData *app)
{
    size_t count = 0;
    const ToolNode *node;
    for (node = app->tools; node != NULL; node = node->next) {
        ++count;
    }
    return count;
}

static size_t count_records(const AppData *app)
{
    size_t count = 0;
    const RecordNode *node;
    for (node = app->records; node != NULL; node = node->next) {
        ++count;
    }
    return count;
}

static size_t count_users(const AppData *app)
{
    size_t count = 0;
    const UserNode *node;
    for (node = app->users; node != NULL; node = node->next) {
        ++count;
    }
    return count;
}

static int can_administer(const AppData *app)
{
    return app->current_role == ROLE_ADMIN;
}

static int can_operate(const AppData *app)
{
    return app->current_role == ROLE_ADMIN || app->current_role == ROLE_OPERATOR;
}

static TmsResult after_change(AppData *app, const wchar_t *action,
                              const wchar_t *detail)
{
    TmsResult save_result = TMS_OK;
    app->model.dirty = 1;
    tms_write_audit(app, action, detail);
    if (app->autosave) {
        save_result = tms_save(app);
    }
    return save_result;
}

static void free_tools(ToolNode *node)
{
    while (node != NULL) {
        ToolNode *next = node->next;
        free(node);
        node = next;
    }
}

static void free_records(RecordNode *node)
{
    while (node != NULL) {
        RecordNode *next = node->next;
        free(node);
        node = next;
    }
}

static void free_users(UserNode *node)
{
    while (node != NULL) {
        UserNode *next = node->next;
        free(node);
        node = next;
    }
}

static TmsResult append_tool(AppData *app, const Tool *tool)
{
    ToolNode *node = (ToolNode *)calloc(1, sizeof(*node));
    ToolNode **tail;
    if (node == NULL) {
        return TMS_ERR_MEMORY;
    }
    node->value = *tool;
    tail = &app->tools;
    while (*tail != NULL) {
        tail = &(*tail)->next;
    }
    *tail = node;
    return TMS_OK;
}

static TmsResult append_record(AppData *app, const BorrowRecord *record)
{
    RecordNode *node = (RecordNode *)calloc(1, sizeof(*node));
    RecordNode **tail;
    if (node == NULL) {
        return TMS_ERR_MEMORY;
    }
    node->value = *record;
    tail = &app->records;
    while (*tail != NULL) {
        tail = &(*tail)->next;
    }
    *tail = node;
    return TMS_OK;
}

static TmsResult append_user(AppData *app, const User *user)
{
    UserNode *node = (UserNode *)calloc(1, sizeof(*node));
    UserNode **tail;
    if (node == NULL) {
        return TMS_ERR_MEMORY;
    }
    node->value = *user;
    tail = &app->users;
    while (*tail != NULL) {
        tail = &(*tail)->next;
    }
    *tail = node;
    return TMS_OK;
}

const wchar_t *tms_result_message(TmsResult result)
{
    static const wchar_t *messages[] = {
        L"操作成功", L"输入数据不合法", L"编号或名称重复", L"未找到目标数据",
        L"可用库存不足", L"当前状态不允许此操作", L"当前账号没有权限",
        L"文件读写失败", L"数据文件损坏", L"用户名或密码错误", L"内存不足"
    };
    if ((int)result < 0 || (size_t)result >= sizeof(messages) / sizeof(messages[0])) {
        return L"未知错误";
    }
    return messages[result];
}

const wchar_t *tms_role_text(UserRole role)
{
    if (role == ROLE_ADMIN) {
        return L"管理员";
    }
    if (role == ROLE_OPERATOR) {
        return L"操作员";
    }
    return L"未登录";
}

const wchar_t *tms_tool_state_text(ToolState state)
{
    return state == TOOL_STATE_DAMAGED ? L"停用/损坏" : L"正常";
}

const wchar_t *tms_borrow_state_text(BorrowState state)
{
    if (state == BORROW_ACTIVE) {
        return L"已借";
    }
    if (state == BORROW_PARTIAL) {
        return L"部分归还";
    }
    return L"已还";
}

void tms_init(AppData *app)
{
    memset(app, 0, sizeof(*app));
    app->next_record_id = 1;
    app->autosave = 1;
    tms_mlp_reset(&app->model, 20260609U);
}

void tms_free(AppData *app)
{
    free_tools(app->tools);
    free_records(app->records);
    free_users(app->users);
    app->tools = NULL;
    app->records = NULL;
    app->users = NULL;
}

TmsResult tms_set_base_dir_from_executable(AppData *app)
{
    wchar_t path[TMS_PATH_CAP];
    DWORD length = GetModuleFileNameW(NULL, path, TMS_PATH_CAP);
    wchar_t *separator;
    if (length == 0 || length >= TMS_PATH_CAP) {
        return TMS_ERR_IO;
    }
    separator = wcsrchr(path, L'\\');
    if (separator == NULL) {
        return TMS_ERR_IO;
    }
    *separator = L'\0';
    return tms_set_base_dir(app, path);
}

TmsResult tms_set_base_dir(AppData *app, const wchar_t *path)
{
    if (text_empty(path) || wcslen(path) >= TMS_PATH_CAP) {
        return TMS_ERR_INVALID;
    }
    copy_text(app->base_dir, TMS_PATH_CAP, path);
    return tms_ensure_directories(app);
}

TmsResult tms_ensure_directories(const AppData *app)
{
    wchar_t path[TMS_PATH_CAP];
    const wchar_t *directories[] = {L"data", L"data\\backup", L"logs", L"exports"};
    size_t i;

    if (text_empty(app->base_dir)) {
        return TMS_ERR_INVALID;
    }
    for (i = 0; i < sizeof(directories) / sizeof(directories[0]); ++i) {
        make_path(app, directories[i], path, TMS_PATH_CAP);
        if (ensure_directory(path) != TMS_OK) {
            return TMS_ERR_IO;
        }
    }
    return TMS_OK;
}

int tms_date_valid(TmsDate date)
{
    static const int month_days[] = {0, 31, 28, 31, 30, 31, 30,
                                     31, 31, 30, 31, 30, 31};
    int days;
    int leap;
    if (date.year < 1970 || date.year > 9999 || date.month < 1 || date.month > 12) {
        return 0;
    }
    leap = (date.year % 4 == 0 && date.year % 100 != 0) || date.year % 400 == 0;
    days = month_days[date.month] + (date.month == 2 && leap);
    return date.day >= 1 && date.day <= days;
}

int tms_date_compare(TmsDate a, TmsDate b)
{
    if (a.year != b.year) {
        return a.year < b.year ? -1 : 1;
    }
    if (a.month != b.month) {
        return a.month < b.month ? -1 : 1;
    }
    if (a.day != b.day) {
        return a.day < b.day ? -1 : 1;
    }
    return 0;
}

int tms_date_is_zero(TmsDate date)
{
    return date.year == 0 && date.month == 0 && date.day == 0;
}

TmsDate tms_today(void)
{
    SYSTEMTIME time;
    TmsDate date;
    GetLocalTime(&time);
    date.year = time.wYear;
    date.month = time.wMonth;
    date.day = time.wDay;
    return date;
}

int tms_date_parse(const wchar_t *text, TmsDate *date)
{
    TmsDate parsed = {0, 0, 0};
    wchar_t extra;
    if (text == NULL || date == NULL ||
        swscanf(text, L"%d-%d-%d%c", &parsed.year, &parsed.month, &parsed.day, &extra) != 3 ||
        !tms_date_valid(parsed)) {
        return 0;
    }
    *date = parsed;
    return 1;
}

void tms_date_format(TmsDate date, wchar_t *buffer, size_t capacity)
{
    if (tms_date_is_zero(date)) {
        copy_text(buffer, capacity, L"-");
    } else {
        _snwprintf(buffer, capacity, L"%04d-%02d-%02d", date.year, date.month, date.day);
        buffer[capacity - 1] = L'\0';
    }
}

int64_t tms_date_to_days(TmsDate date)
{
    int year = date.year;
    unsigned month = (unsigned)date.month;
    unsigned day = (unsigned)date.day;
    unsigned adjusted_month;
    int era;
    unsigned year_of_era;
    unsigned day_of_year;
    unsigned day_of_era;
    year -= month <= 2;
    era = (year >= 0 ? year : year - 399) / 400;
    year_of_era = (unsigned)(year - era * 400);
    adjusted_month = month > 2 ? month - 3U : month + 9U;
    day_of_year = (153U * adjusted_month + 2U) / 5U + day - 1U;
    day_of_era = year_of_era * 365U + year_of_era / 4U - year_of_era / 100U + day_of_year;
    return (int64_t)era * 146097 + (int64_t)day_of_era - 719468;
}

Tool *tms_find_tool(AppData *app, const wchar_t *id)
{
    ToolNode *node;
    for (node = app->tools; node != NULL; node = node->next) {
        if (_wcsicmp(node->value.id, id) == 0) {
            return &node->value;
        }
    }
    return NULL;
}

BorrowRecord *tms_find_record(AppData *app, uint64_t id)
{
    RecordNode *node;
    for (node = app->records; node != NULL; node = node->next) {
        if (node->value.id == id) {
            return &node->value;
        }
    }
    return NULL;
}

User *tms_find_user(AppData *app, const wchar_t *username)
{
    UserNode *node;
    for (node = app->users; node != NULL; node = node->next) {
        if (_wcsicmp(node->value.username, username) == 0) {
            return &node->value;
        }
    }
    return NULL;
}

int tms_tool_matches(const Tool *tool, const ToolFilter *filter)
{
    if (filter == NULL) {
        return !tool->archived;
    }
    if (!filter->include_archived && tool->archived) {
        return 0;
    }
    if (!text_empty(filter->id) && _wcsicmp(tool->id, filter->id) != 0) {
        return 0;
    }
    return contains_text_ci(tool->name, filter->name) &&
           contains_text_ci(tool->type, filter->type);
}

int tms_record_is_overdue(const BorrowRecord *record, TmsDate today)
{
    return record->state != BORROW_RETURNED && tms_date_compare(record->due_date, today) < 0;
}

int tms_record_matches(const BorrowRecord *record, const RecordFilter *filter)
{
    if (filter == NULL) {
        return 1;
    }
    if (filter->record_id != 0 && record->id != filter->record_id) {
        return 0;
    }
    if (!text_empty(filter->tool_id) && _wcsicmp(record->tool_id, filter->tool_id) != 0) {
        return 0;
    }
    if (!contains_text_ci(record->borrower, filter->borrower)) {
        return 0;
    }
    if (filter->state >= 0 && record->state != (BorrowState)filter->state) {
        return 0;
    }
    if (filter->overdue_only && !tms_record_is_overdue(record, tms_today())) {
        return 0;
    }
    if (filter->use_start_date && tms_date_compare(record->borrow_date, filter->start_date) < 0) {
        return 0;
    }
    if (filter->use_end_date && tms_date_compare(record->borrow_date, filter->end_date) > 0) {
        return 0;
    }
    return 1;
}

size_t tms_visit_tools(const AppData *app, const ToolFilter *filter,
                       ToolVisitor visitor, void *context)
{
    size_t count = 0;
    const ToolNode *node;
    for (node = app->tools; node != NULL; node = node->next) {
        if (tms_tool_matches(&node->value, filter)) {
            ++count;
            if (visitor != NULL && !visitor(&node->value, context)) {
                break;
            }
        }
    }
    return count;
}

size_t tms_visit_records(const AppData *app, const RecordFilter *filter,
                         RecordVisitor visitor, void *context)
{
    size_t count = 0;
    size_t index = 0;
    const BorrowRecord **matches;
    const RecordNode *node;
    for (node = app->records; node != NULL; node = node->next) {
        if (tms_record_matches(&node->value, filter)) {
            ++count;
        }
    }
    if (visitor == NULL || count == 0) {
        return count;
    }
    matches = (const BorrowRecord **)malloc(count * sizeof(*matches));
    if (matches == NULL) {
        for (node = app->records; node != NULL; node = node->next) {
            if (tms_record_matches(&node->value, filter) &&
                !visitor(&node->value, context)) {
                break;
            }
        }
        return count;
    }
    for (node = app->records; node != NULL; node = node->next) {
        if (tms_record_matches(&node->value, filter)) {
            matches[index++] = &node->value;
        }
    }
    {
        size_t i;
        size_t j;
        for (i = 1; i < count; ++i) {
            const BorrowRecord *value = matches[i];
            j = i;
            while (j > 0 &&
                   (tms_date_compare(matches[j - 1]->borrow_date,
                                     value->borrow_date) < 0 ||
                    (tms_date_compare(matches[j - 1]->borrow_date,
                                      value->borrow_date) == 0 &&
                     matches[j - 1]->id < value->id))) {
                matches[j] = matches[j - 1];
                --j;
            }
            matches[j] = value;
        }
        for (i = 0; i < count; ++i) {
            if (!visitor(matches[i], context)) {
                break;
            }
        }
    }
    free(matches);
    return count;
}

static int tool_valid(const Tool *tool)
{
    return tool != NULL && !text_empty(tool->id) && !text_empty(tool->name) &&
           !text_empty(tool->type) && !text_empty(tool->location) &&
           tool->available >= 0 && tool->borrowed >= 0 && tool->damaged >= 0 &&
           tool->unit_price >= 0.0 && isfinite(tool->unit_price) &&
           tool->safety_stock >= 0 &&
           (tool->state == TOOL_STATE_NORMAL || tool->state == TOOL_STATE_DAMAGED);
}

TmsResult tms_add_tool(AppData *app, const Tool *tool)
{
    TmsResult result;
    wchar_t detail[TMS_TEXT_LARGE];
    if (!can_administer(app)) {
        return TMS_ERR_PERMISSION;
    }
    if (!tool_valid(tool)) {
        return TMS_ERR_INVALID;
    }
    if (tms_find_tool(app, tool->id) != NULL) {
        return TMS_ERR_DUPLICATE;
    }
    result = append_tool(app, tool);
    if (result != TMS_OK) {
        return result;
    }
    _snwprintf(detail, TMS_TEXT_LARGE, L"新增工具 %ls (%ls)", tool->id, tool->name);
    return after_change(app, L"新增工具", detail);
}

TmsResult tms_update_tool(AppData *app, const wchar_t *id, const Tool *replacement)
{
    Tool *current;
    Tool updated;
    wchar_t detail[TMS_TEXT_LARGE];
    if (!can_administer(app)) {
        return TMS_ERR_PERMISSION;
    }
    current = tms_find_tool(app, id);
    if (current == NULL) {
        return TMS_ERR_NOT_FOUND;
    }
    updated = *replacement;
    copy_text(updated.id, TMS_TEXT_SMALL, current->id);
    updated.borrowed = current->borrowed;
    updated.archived = current->archived;
    if (!tool_valid(&updated)) {
        return TMS_ERR_INVALID;
    }
    *current = updated;
    _snwprintf(detail, TMS_TEXT_LARGE, L"修改工具 %ls", id);
    return after_change(app, L"修改工具", detail);
}

TmsResult tms_delete_or_archive_tool(AppData *app, const wchar_t *id, int *archived)
{
    ToolNode **link;
    RecordNode *record;
    int referenced = 0;
    wchar_t detail[TMS_TEXT_LARGE];
    if (!can_administer(app)) {
        return TMS_ERR_PERMISSION;
    }
    for (record = app->records; record != NULL; record = record->next) {
        if (_wcsicmp(record->value.tool_id, id) == 0) {
            referenced = 1;
            break;
        }
    }
    link = &app->tools;
    while (*link != NULL && _wcsicmp((*link)->value.id, id) != 0) {
        link = &(*link)->next;
    }
    if (*link == NULL) {
        return TMS_ERR_NOT_FOUND;
    }
    if ((*link)->value.borrowed > 0) {
        return TMS_ERR_STATE;
    }
    if (referenced) {
        (*link)->value.archived = 1;
        if (archived != NULL) {
            *archived = 1;
        }
        _snwprintf(detail, TMS_TEXT_LARGE, L"归档工具 %ls（保留历史记录）", id);
    } else {
        ToolNode *deleted = *link;
        *link = deleted->next;
        free(deleted);
        if (archived != NULL) {
            *archived = 0;
        }
        _snwprintf(detail, TMS_TEXT_LARGE, L"删除工具 %ls", id);
    }
    return after_change(app, referenced ? L"归档工具" : L"删除工具", detail);
}

TmsResult tms_borrow_tool(AppData *app, const wchar_t *tool_id,
                          const wchar_t *borrower, int quantity,
                          TmsDate borrow_date, TmsDate due_date,
                          uint64_t *record_id)
{
    Tool *tool;
    BorrowRecord record;
    TmsResult result;
    wchar_t detail[TMS_TEXT_LARGE];
    if (!can_operate(app)) {
        return TMS_ERR_PERMISSION;
    }
    if (text_empty(tool_id) || text_empty(borrower) || quantity <= 0 ||
        !tms_date_valid(borrow_date) || !tms_date_valid(due_date) ||
        tms_date_compare(due_date, borrow_date) < 0) {
        return TMS_ERR_INVALID;
    }
    tool = tms_find_tool(app, tool_id);
    if (tool == NULL || tool->archived) {
        return TMS_ERR_NOT_FOUND;
    }
    if (tool->state != TOOL_STATE_NORMAL) {
        return TMS_ERR_STATE;
    }
    if (tool->available < quantity) {
        return TMS_ERR_STOCK;
    }
    memset(&record, 0, sizeof(record));
    record.id = app->next_record_id;
    copy_text(record.tool_id, TMS_TEXT_SMALL, tool->id);
    copy_text(record.borrower, TMS_TEXT_MEDIUM, borrower);
    record.borrow_date = borrow_date;
    record.due_date = due_date;
    record.quantity = quantity;
    record.state = BORROW_ACTIVE;
    copy_text(record.operator_name, TMS_TEXT_SMALL, app->current_user);
    result = append_record(app, &record);
    if (result != TMS_OK) {
        return result;
    }
    ++app->next_record_id;
    tool->available -= quantity;
    tool->borrowed += quantity;
    if (record_id != NULL) {
        *record_id = record.id;
    }
    _snwprintf(detail, TMS_TEXT_LARGE, L"记录 %llu，工具 %ls，数量 %d，借用人 %ls",
               (unsigned long long)record.id, tool->id, quantity, borrower);
    return after_change(app, L"借用工具", detail);
}

TmsResult tms_return_tool(AppData *app, uint64_t record_id,
                          int quantity, int damaged_quantity,
                          TmsDate return_date)
{
    BorrowRecord *record;
    Tool *tool;
    int remaining;
    wchar_t detail[TMS_TEXT_LARGE];
    if (!can_operate(app)) {
        return TMS_ERR_PERMISSION;
    }
    record = tms_find_record(app, record_id);
    if (record == NULL) {
        return TMS_ERR_NOT_FOUND;
    }
    if (!tms_date_valid(return_date) || quantity <= 0 || damaged_quantity < 0 ||
        damaged_quantity > quantity || tms_date_compare(return_date, record->borrow_date) < 0) {
        return TMS_ERR_INVALID;
    }
    remaining = record->quantity - record->returned_quantity;
    if (record->state == BORROW_RETURNED || quantity > remaining) {
        return TMS_ERR_STATE;
    }
    tool = tms_find_tool(app, record->tool_id);
    if (tool == NULL || tool->borrowed < quantity) {
        return TMS_ERR_STATE;
    }
    tool->borrowed -= quantity;
    tool->available += quantity - damaged_quantity;
    tool->damaged += damaged_quantity;
    record->returned_quantity += quantity;
    record->damaged_quantity += damaged_quantity;
    record->return_date = return_date;
    record->state = record->returned_quantity == record->quantity
                        ? BORROW_RETURNED : BORROW_PARTIAL;
    _snwprintf(detail, TMS_TEXT_LARGE, L"记录 %llu，归还 %d，损坏 %d",
               (unsigned long long)record_id, quantity, damaged_quantity);
    return after_change(app, L"归还工具", detail);
}

TmsResult tms_return_tool_by_tool(AppData *app, const wchar_t *tool_id,
                                  int quantity, int damaged_quantity,
                                  TmsDate return_date, uint64_t *record_id)
{
    RecordNode *node;
    BorrowRecord *selected = NULL;
    for (node = app->records; node != NULL; node = node->next) {
        if (_wcsicmp(node->value.tool_id, tool_id) == 0 &&
            node->value.state != BORROW_RETURNED &&
            (selected == NULL || node->value.id < selected->id)) {
            selected = &node->value;
        }
    }
    if (selected == NULL) {
        return TMS_ERR_NOT_FOUND;
    }
    if (record_id != NULL) {
        *record_id = selected->id;
    }
    return tms_return_tool(app, selected->id, quantity, damaged_quantity, return_date);
}

TmsStats tms_calculate_stats(const AppData *app)
{
    TmsStats stats;
    const ToolNode *tool;
    const RecordNode *record;
    TmsDate today = tms_today();
    memset(&stats, 0, sizeof(stats));
    for (tool = app->tools; tool != NULL; tool = tool->next) {
        int total;
        if (tool->value.archived) {
            continue;
        }
        total = tool->value.available + tool->value.borrowed + tool->value.damaged;
        ++stats.tool_kinds;
        stats.available_units += tool->value.available;
        stats.borrowed_units += tool->value.borrowed;
        stats.damaged_units += tool->value.damaged;
        stats.total_units += total;
        stats.total_value += total * tool->value.unit_price;
        if (tool->value.available < tool->value.safety_stock) {
            ++stats.low_stock_kinds;
        }
    }
    for (record = app->records; record != NULL; record = record->next) {
        if (record->value.state != BORROW_RETURNED) {
            ++stats.active_records;
        }
        if (tms_record_is_overdue(&record->value, today)) {
            ++stats.overdue_records;
        }
    }
    return stats;
}

int tms_tool_borrow_count(const AppData *app, const wchar_t *tool_id)
{
    int count = 0;
    const RecordNode *node;
    for (node = app->records; node != NULL; node = node->next) {
        if (_wcsicmp(node->value.tool_id, tool_id) == 0) {
            count += node->value.quantity;
        }
    }
    return count;
}

static TmsResult derive_password_hash(const wchar_t *password,
                                      const uint8_t salt[16],
                                      uint8_t hash[32])
{
    BCRYPT_ALG_HANDLE algorithm = NULL;
    NTSTATUS status;
    size_t password_bytes;
    if (text_empty(password)) {
        return TMS_ERR_INVALID;
    }
    password_bytes = wcslen(password) * sizeof(wchar_t);
    status = BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, NULL,
                                         BCRYPT_ALG_HANDLE_HMAC_FLAG);
    if (status < 0) {
        return TMS_ERR_AUTH;
    }
    status = BCryptDeriveKeyPBKDF2(algorithm,
                                  (PUCHAR)password, (ULONG)password_bytes,
                                  (PUCHAR)salt, 16,
                                  TMS_PBKDF2_ITERATIONS,
                                  hash, 32, 0);
    BCryptCloseAlgorithmProvider(algorithm, 0);
    return status < 0 ? TMS_ERR_AUTH : TMS_OK;
}

TmsResult tms_create_user(AppData *app, const wchar_t *username,
                          const wchar_t *password, UserRole role)
{
    User user;
    TmsResult result;
    wchar_t detail[TMS_TEXT_LARGE];
    if (!can_administer(app) && app->users != NULL) {
        return TMS_ERR_PERMISSION;
    }
    if (text_empty(username) || text_empty(password) || wcslen(password) < 6 ||
        (role != ROLE_ADMIN && role != ROLE_OPERATOR)) {
        return TMS_ERR_INVALID;
    }
    if (tms_find_user(app, username) != NULL) {
        return TMS_ERR_DUPLICATE;
    }
    memset(&user, 0, sizeof(user));
    copy_text(user.username, TMS_TEXT_SMALL, username);
    user.role = role;
    user.enabled = 1;
    if (BCryptGenRandom(NULL, user.salt, sizeof(user.salt),
                        BCRYPT_USE_SYSTEM_PREFERRED_RNG) < 0) {
        return TMS_ERR_AUTH;
    }
    result = derive_password_hash(password, user.salt, user.password_hash);
    if (result != TMS_OK) {
        return result;
    }
    result = append_user(app, &user);
    if (result != TMS_OK) {
        return result;
    }
    _snwprintf(detail, TMS_TEXT_LARGE, L"创建用户 %ls，角色 %ls",
               username, tms_role_text(role));
    tms_write_audit(app, L"创建用户", detail);
    return app->autosave ? tms_save(app) : TMS_OK;
}

TmsResult tms_set_user_enabled(AppData *app, const wchar_t *username, int enabled)
{
    User *user;
    if (!can_administer(app)) {
        return TMS_ERR_PERMISSION;
    }
    user = tms_find_user(app, username);
    if (user == NULL) {
        return TMS_ERR_NOT_FOUND;
    }
    if (_wcsicmp(username, app->current_user) == 0 && !enabled) {
        return TMS_ERR_STATE;
    }
    user->enabled = !!enabled;
    tms_write_audit(app, enabled ? L"启用用户" : L"停用用户", username);
    return app->autosave ? tms_save(app) : TMS_OK;
}

TmsResult tms_change_password(AppData *app, const wchar_t *username,
                              const wchar_t *new_password)
{
    User *user;
    TmsResult result;
    if (!can_administer(app) && _wcsicmp(username, app->current_user) != 0) {
        return TMS_ERR_PERMISSION;
    }
    if (wcslen(new_password) < 6) {
        return TMS_ERR_INVALID;
    }
    user = tms_find_user(app, username);
    if (user == NULL) {
        return TMS_ERR_NOT_FOUND;
    }
    if (BCryptGenRandom(NULL, user->salt, sizeof(user->salt),
                        BCRYPT_USE_SYSTEM_PREFERRED_RNG) < 0) {
        return TMS_ERR_AUTH;
    }
    result = derive_password_hash(new_password, user->salt, user->password_hash);
    if (result != TMS_OK) {
        return result;
    }
    tms_write_audit(app, L"修改密码", username);
    return app->autosave ? tms_save(app) : TMS_OK;
}

TmsResult tms_login(AppData *app, const wchar_t *username, const wchar_t *password)
{
    User *user = tms_find_user(app, username);
    uint8_t hash[32];
    uint8_t difference = 0;
    size_t i;
    TmsResult result;
    if (user == NULL || !user->enabled) {
        return TMS_ERR_AUTH;
    }
    result = derive_password_hash(password, user->salt, hash);
    if (result != TMS_OK) {
        return result;
    }
    for (i = 0; i < sizeof(hash); ++i) {
        difference |= hash[i] ^ user->password_hash[i];
    }
    SecureZeroMemory(hash, sizeof(hash));
    if (difference != 0) {
        return TMS_ERR_AUTH;
    }
    copy_text(app->current_user, TMS_TEXT_SMALL, user->username);
    app->current_role = user->role;
    tms_write_audit(app, L"登录系统", tms_role_text(user->role));
    return TMS_OK;
}

void tms_logout(AppData *app)
{
    if (app->current_role != ROLE_NONE) {
        tms_write_audit(app, L"退出登录", L"用户退出系统");
    }
    app->current_user[0] = L'\0';
    app->current_role = ROLE_NONE;
}

static TmsResult write_atomic_file(const wchar_t *path, const void *header,
                                   size_t header_size, const void *payload,
                                   size_t payload_size)
{
    wchar_t temp[TMS_PATH_CAP];
    wchar_t backup[TMS_PATH_CAP];
    FILE *file;
    _snwprintf(temp, TMS_PATH_CAP, L"%ls.tmp", path);
    _snwprintf(backup, TMS_PATH_CAP, L"%ls.bak", path);
    file = _wfopen(temp, L"wb");
    if (file == NULL) {
        return TMS_ERR_IO;
    }
    if (fwrite(header, 1, header_size, file) != header_size ||
        (payload_size > 0 && fwrite(payload, 1, payload_size, file) != payload_size) ||
        fflush(file) != 0) {
        fclose(file);
        _wremove(temp);
        return TMS_ERR_IO;
    }
    fclose(file);
    if (GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES) {
        CopyFileW(path, backup, FALSE);
    }
    if (!MoveFileExW(temp, path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        _wremove(temp);
        return TMS_ERR_IO;
    }
    return TMS_OK;
}

TmsResult tms_save(AppData *app)
{
    StateHeader header;
    uint8_t *payload;
    uint8_t *cursor;
    size_t tool_count = count_tools(app);
    size_t record_count = count_records(app);
    size_t user_count = count_users(app);
    size_t payload_size = tool_count * sizeof(Tool) +
                          record_count * sizeof(BorrowRecord) +
                          user_count * sizeof(User);
    wchar_t path[TMS_PATH_CAP];
    ToolNode *tool;
    RecordNode *record;
    UserNode *user;

    payload = payload_size == 0 ? NULL : (uint8_t *)malloc(payload_size);
    if (payload_size > 0 && payload == NULL) {
        return TMS_ERR_MEMORY;
    }
    cursor = payload;
    for (tool = app->tools; tool != NULL; tool = tool->next) {
        memcpy(cursor, &tool->value, sizeof(Tool));
        cursor += sizeof(Tool);
    }
    for (record = app->records; record != NULL; record = record->next) {
        memcpy(cursor, &record->value, sizeof(BorrowRecord));
        cursor += sizeof(BorrowRecord);
    }
    for (user = app->users; user != NULL; user = user->next) {
        memcpy(cursor, &user->value, sizeof(User));
        cursor += sizeof(User);
    }
    memset(&header, 0, sizeof(header));
    memcpy(header.magic, "TMSDB01", 7);
    header.version = TMS_DB_VERSION;
    header.tool_count = (uint32_t)tool_count;
    header.record_count = (uint32_t)record_count;
    header.user_count = (uint32_t)user_count;
    header.next_record_id = app->next_record_id;
    header.payload_size = (uint32_t)payload_size;
    header.crc32 = crc32_bytes(payload, payload_size);
    make_path(app, L"data\\state.bin", path, TMS_PATH_CAP);
    {
        TmsResult result = write_atomic_file(path, &header, sizeof(header),
                                             payload, payload_size);
        free(payload);
        return result;
    }
}

static TmsResult load_state_path(AppData *app, const wchar_t *path)
{
    FILE *file = _wfopen(path, L"rb");
    StateHeader header;
    uint8_t *payload;
    uint8_t *cursor;
    uint64_t expected_size;
    uint32_t i;
    AppData loaded;
    TmsResult result = TMS_OK;

    if (file == NULL) {
        return errno == ENOENT ? TMS_ERR_NOT_FOUND : TMS_ERR_IO;
    }
    if (fread(&header, 1, sizeof(header), file) != sizeof(header) ||
        memcmp(header.magic, "TMSDB01", 7) != 0 ||
        header.version != TMS_DB_VERSION) {
        fclose(file);
        return TMS_ERR_CORRUPT;
    }
    expected_size = (uint64_t)header.tool_count * sizeof(Tool) +
                    (uint64_t)header.record_count * sizeof(BorrowRecord) +
                    (uint64_t)header.user_count * sizeof(User);
    if (expected_size != header.payload_size || expected_size > 128ULL * 1024ULL * 1024ULL) {
        fclose(file);
        return TMS_ERR_CORRUPT;
    }
    payload = header.payload_size == 0 ? NULL : (uint8_t *)malloc(header.payload_size);
    if (header.payload_size > 0 && payload == NULL) {
        fclose(file);
        return TMS_ERR_MEMORY;
    }
    if (header.payload_size > 0 &&
        fread(payload, 1, header.payload_size, file) != header.payload_size) {
        free(payload);
        fclose(file);
        return TMS_ERR_CORRUPT;
    }
    fclose(file);
    if (crc32_bytes(payload, header.payload_size) != header.crc32) {
        free(payload);
        return TMS_ERR_CORRUPT;
    }
    tms_init(&loaded);
    loaded.autosave = 0;
    copy_text(loaded.base_dir, TMS_PATH_CAP, app->base_dir);
    loaded.next_record_id = header.next_record_id == 0 ? 1 : header.next_record_id;
    cursor = payload;
    for (i = 0; i < header.tool_count && result == TMS_OK; ++i) {
        result = append_tool(&loaded, (const Tool *)cursor);
        cursor += sizeof(Tool);
    }
    for (i = 0; i < header.record_count && result == TMS_OK; ++i) {
        result = append_record(&loaded, (const BorrowRecord *)cursor);
        cursor += sizeof(BorrowRecord);
    }
    for (i = 0; i < header.user_count && result == TMS_OK; ++i) {
        result = append_user(&loaded, (const User *)cursor);
        cursor += sizeof(User);
    }
    free(payload);
    if (result != TMS_OK) {
        tms_free(&loaded);
        return result;
    }
    tms_free(app);
    app->tools = loaded.tools;
    app->records = loaded.records;
    app->users = loaded.users;
    app->next_record_id = loaded.next_record_id;
    app->model = loaded.model;
    app->autosave = 1;
    app->current_role = ROLE_NONE;
    app->current_user[0] = L'\0';
    return TMS_OK;
}

TmsResult tms_load(AppData *app, int *used_backup)
{
    wchar_t path[TMS_PATH_CAP];
    wchar_t backup[TMS_PATH_CAP];
    TmsResult result;
    if (used_backup != NULL) {
        *used_backup = 0;
    }
    make_path(app, L"data\\state.bin", path, TMS_PATH_CAP);
    result = load_state_path(app, path);
    if (result == TMS_OK) {
        tms_load_model(app);
        return TMS_OK;
    }
    if (result == TMS_ERR_NOT_FOUND) {
        int previous_autosave = app->autosave;
        app->autosave = 0;
        result = tms_create_user(app, L"admin", L"admin123", ROLE_ADMIN);
        app->autosave = previous_autosave;
        if (result == TMS_OK) {
            result = tms_save(app);
        }
        return result;
    }
    _snwprintf(backup, TMS_PATH_CAP, L"%ls.bak", path);
    result = load_state_path(app, backup);
    if (result == TMS_OK) {
        if (used_backup != NULL) {
            *used_backup = 1;
        }
        tms_save(app);
        tms_load_model(app);
        return TMS_OK;
    }
    return TMS_ERR_CORRUPT;
}

TmsResult tms_save_model(AppData *app)
{
    ModelHeader header;
    wchar_t path[TMS_PATH_CAP];
    memset(&header, 0, sizeof(header));
    memcpy(header.magic, "TMSMLP1", 7);
    header.version = TMS_MODEL_VERSION;
    header.payload_size = sizeof(app->model);
    header.crc32 = crc32_bytes((const uint8_t *)&app->model, sizeof(app->model));
    make_path(app, L"data\\model.bin", path, TMS_PATH_CAP);
    return write_atomic_file(path, &header, sizeof(header),
                             &app->model, sizeof(app->model));
}

TmsResult tms_load_model(AppData *app)
{
    ModelHeader header;
    MlpModel model;
    wchar_t path[TMS_PATH_CAP];
    FILE *file;
    make_path(app, L"data\\model.bin", path, TMS_PATH_CAP);
    file = _wfopen(path, L"rb");
    if (file == NULL) {
        return TMS_ERR_NOT_FOUND;
    }
    if (fread(&header, 1, sizeof(header), file) != sizeof(header) ||
        fread(&model, 1, sizeof(model), file) != sizeof(model)) {
        fclose(file);
        return TMS_ERR_CORRUPT;
    }
    fclose(file);
    if (memcmp(header.magic, "TMSMLP1", 7) != 0 ||
        header.version != TMS_MODEL_VERSION ||
        header.payload_size != sizeof(model) ||
        header.crc32 != crc32_bytes((const uint8_t *)&model, sizeof(model))) {
        return TMS_ERR_CORRUPT;
    }
    app->model = model;
    return TMS_OK;
}

static int utf8_from_wide(const wchar_t *text, char **output)
{
    int size = WideCharToMultiByte(CP_UTF8, 0, text, -1, NULL, 0, NULL, NULL);
    char *buffer;
    if (size <= 0) {
        return 0;
    }
    buffer = (char *)malloc((size_t)size);
    if (buffer == NULL) {
        return 0;
    }
    if (!WideCharToMultiByte(CP_UTF8, 0, text, -1, buffer, size, NULL, NULL)) {
        free(buffer);
        return 0;
    }
    *output = buffer;
    return 1;
}

TmsResult tms_write_audit(const AppData *app, const wchar_t *action,
                          const wchar_t *detail)
{
    wchar_t path[TMS_PATH_CAP];
    wchar_t line[512];
    char *utf8 = NULL;
    FILE *file;
    SYSTEMTIME now;
    GetLocalTime(&now);
    make_path(app, L"logs\\audit.log", path, TMS_PATH_CAP);
    _snwprintf(line, 512, L"%04u-%02u-%02u %02u:%02u:%02u\t%ls\t%ls\t%ls\r\n",
               now.wYear, now.wMonth, now.wDay, now.wHour, now.wMinute, now.wSecond,
               text_empty(app->current_user) ? L"SYSTEM" : app->current_user,
               action, detail == NULL ? L"" : detail);
    if (!utf8_from_wide(line, &utf8)) {
        return TMS_ERR_MEMORY;
    }
    file = _wfopen(path, L"ab");
    if (file == NULL) {
        free(utf8);
        return TMS_ERR_IO;
    }
    fwrite(utf8, 1, strlen(utf8), file);
    fclose(file);
    free(utf8);
    return TMS_OK;
}

static void csv_write_text(FILE *file, const wchar_t *text)
{
    char *utf8 = NULL;
    const char *cursor;
    fputc('"', file);
    if (utf8_from_wide(text == NULL ? L"" : text, &utf8)) {
        for (cursor = utf8; *cursor != '\0'; ++cursor) {
            if (*cursor == '"') {
                fputc('"', file);
            }
            fputc(*cursor, file);
        }
        free(utf8);
    }
    fputc('"', file);
}

static FILE *open_csv(const wchar_t *path)
{
    static const unsigned char bom[] = {0xEF, 0xBB, 0xBF};
    FILE *file = _wfopen(path, L"wb");
    if (file != NULL) {
        fwrite(bom, 1, sizeof(bom), file);
    }
    return file;
}

TmsResult tms_export_tools_csv(const AppData *app, const wchar_t *path)
{
    const ToolNode *node;
    FILE *file = open_csv(path);
    if (file == NULL) {
        return TMS_ERR_IO;
    }
    fprintf(file, "工具编号,名称,类型,可用,借出,损坏,状态,位置,单价,安全库存,归档\r\n");
    for (node = app->tools; node != NULL; node = node->next) {
        csv_write_text(file, node->value.id); fputc(',', file);
        csv_write_text(file, node->value.name); fputc(',', file);
        csv_write_text(file, node->value.type);
        fprintf(file, ",%d,%d,%d,", node->value.available,
                node->value.borrowed, node->value.damaged);
        csv_write_text(file, tms_tool_state_text(node->value.state)); fputc(',', file);
        csv_write_text(file, node->value.location);
        fprintf(file, ",%.2f,%d,%s\r\n", node->value.unit_price,
                node->value.safety_stock, node->value.archived ? "是" : "否");
    }
    fclose(file);
    return TMS_OK;
}

TmsResult tms_export_records_csv(const AppData *app, const wchar_t *path)
{
    const RecordNode *node;
    wchar_t borrow[16], due[16], returned[16];
    FILE *file = open_csv(path);
    if (file == NULL) {
        return TMS_ERR_IO;
    }
    fprintf(file, "记录编号,工具编号,借用人,借用日期,应还日期,归还日期,借用数量,已还数量,损坏数量,状态,经办人\r\n");
    for (node = app->records; node != NULL; node = node->next) {
        tms_date_format(node->value.borrow_date, borrow, 16);
        tms_date_format(node->value.due_date, due, 16);
        tms_date_format(node->value.return_date, returned, 16);
        fprintf(file, "%llu,", (unsigned long long)node->value.id);
        csv_write_text(file, node->value.tool_id); fputc(',', file);
        csv_write_text(file, node->value.borrower); fputc(',', file);
        csv_write_text(file, borrow); fputc(',', file);
        csv_write_text(file, due); fputc(',', file);
        csv_write_text(file, returned);
        fprintf(file, ",%d,%d,%d,", node->value.quantity,
                node->value.returned_quantity, node->value.damaged_quantity);
        csv_write_text(file, tms_borrow_state_text(node->value.state)); fputc(',', file);
        csv_write_text(file, node->value.operator_name); fprintf(file, "\r\n");
    }
    fclose(file);
    return TMS_OK;
}

TmsResult tms_export_stats_csv(const AppData *app, const wchar_t *path)
{
    TmsStats stats = tms_calculate_stats(app);
    FILE *file = open_csv(path);
    if (file == NULL) {
        return TMS_ERR_IO;
    }
    fprintf(file, "指标,数值\r\n");
    fprintf(file, "工具种类,%d\r\n总数量,%d\r\n可用数量,%d\r\n借出数量,%d\r\n损坏数量,%d\r\n",
            stats.tool_kinds, stats.total_units, stats.available_units,
            stats.borrowed_units, stats.damaged_units);
    fprintf(file, "低库存种类,%d\r\n未完成借用,%d\r\n逾期记录,%d\r\n总价值,%.2f\r\n",
            stats.low_stock_kinds, stats.active_records, stats.overdue_records,
            stats.total_value);
    fclose(file);
    return TMS_OK;
}

static TmsDate add_days(TmsDate date, int days)
{
    SYSTEMTIME system_time = {0};
    FILETIME file_time;
    ULARGE_INTEGER value;
    system_time.wYear = (WORD)date.year;
    system_time.wMonth = (WORD)date.month;
    system_time.wDay = (WORD)date.day;
    SystemTimeToFileTime(&system_time, &file_time);
    value.LowPart = file_time.dwLowDateTime;
    value.HighPart = file_time.dwHighDateTime;
    value.QuadPart += (uint64_t)(int64_t)days * 864000000000ULL;
    file_time.dwLowDateTime = value.LowPart;
    file_time.dwHighDateTime = value.HighPart;
    FileTimeToSystemTime(&file_time, &system_time);
    date.year = system_time.wYear;
    date.month = system_time.wMonth;
    date.day = system_time.wDay;
    return date;
}

TmsResult tms_seed_demo_data(AppData *app)
{
    static const Tool tools[] = {
        {L"T001", L"数显游标卡尺", L"测量工具", 18, 0, 1, TOOL_STATE_NORMAL, L"A区-01架", 268.00, 8, 0},
        {L"T002", L"锂电冲击钻", L"电动工具", 9, 0, 2, TOOL_STATE_NORMAL, L"B区-03架", 699.00, 5, 0},
        {L"T003", L"扭力扳手", L"装配工具", 14, 0, 0, TOOL_STATE_NORMAL, L"A区-05架", 459.00, 6, 0},
        {L"T004", L"绝缘万用表", L"检测工具", 7, 0, 1, TOOL_STATE_NORMAL, L"C区-02柜", 388.00, 5, 0},
        {L"T005", L"角向磨光机", L"电动工具", 5, 0, 1, TOOL_STATE_NORMAL, L"B区-04架", 529.00, 4, 0},
        {L"T006", L"工业内窥镜", L"检测工具", 3, 0, 0, TOOL_STATE_NORMAL, L"C区-01柜", 1280.00, 3, 0}
    };
    static const wchar_t *borrowers[] = {
        L"张伟", L"李娜", L"王强", L"陈晨", L"刘洋", L"赵敏"
    };
    TmsDate today = tms_today();
    int old_autosave = app->autosave;
    UserRole old_role = app->current_role;
    wchar_t old_user[TMS_TEXT_SMALL];
    size_t i;
    int week;
    copy_text(old_user, TMS_TEXT_SMALL, app->current_user);
    if (app->tools != NULL || app->records != NULL) {
        return TMS_ERR_STATE;
    }
    app->autosave = 0;
    app->current_role = ROLE_ADMIN;
    copy_text(app->current_user, TMS_TEXT_SMALL, L"admin");
    if (tms_find_user(app, L"operator") == NULL) {
        tms_create_user(app, L"operator", L"operator123", ROLE_OPERATOR);
    }
    for (i = 0; i < sizeof(tools) / sizeof(tools[0]); ++i) {
        TmsResult result = tms_add_tool(app, &tools[i]);
        if (result != TMS_OK) {
            app->autosave = old_autosave;
            app->current_role = old_role;
            copy_text(app->current_user, TMS_TEXT_SMALL, old_user);
            return result;
        }
    }
    for (week = 40; week >= 0; --week) {
        size_t tool_index = (size_t)(week % 6);
        int quantity = 1 + (week * 7 + (int)tool_index) % 3;
        uint64_t record_id = 0;
        TmsDate borrow_date = add_days(today, -week * 7 - 2);
        TmsDate due_date = add_days(borrow_date, 10);
        Tool *tool = tms_find_tool(app, tools[tool_index].id);
        if (tool != NULL && tool->available >= quantity) {
            tms_borrow_tool(app, tool->id, borrowers[week % 6], quantity,
                            borrow_date, due_date, &record_id);
            if (week > 1 || week % 3 != 0) {
                tms_return_tool(app, record_id, quantity, week % 13 == 0 ? 1 : 0,
                                add_days(borrow_date, 5 + week % 4));
            }
        }
    }
    app->autosave = old_autosave;
    app->current_role = old_role;
    copy_text(app->current_user, TMS_TEXT_SMALL, old_user);
    tms_write_audit(app, L"生成演示数据", L"创建工具和历史借还记录");
    return tms_save(app);
}
