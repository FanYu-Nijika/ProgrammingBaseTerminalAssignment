#include "tms.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

static int failures = 0;

#define CHECK(condition) \
    do { \
        if (!(condition)) { \
            fwprintf(stderr, L"FAIL %S:%d: %S\n", __FILE__, __LINE__, #condition); \
            ++failures; \
        } \
    } while (0)

static void test_dates(void)
{
    TmsDate date;
    wchar_t text[16];
    CHECK(tms_date_parse(L"2026-06-09", &date));
    CHECK(date.year == 2026 && date.month == 6 && date.day == 9);
    CHECK(!tms_date_parse(L"2026-02-30", &date));
    CHECK(tms_date_compare((TmsDate){2026, 1, 1}, (TmsDate){2026, 1, 2}) < 0);
    tms_date_format((TmsDate){2026, 6, 9}, text, 16);
    CHECK(wcscmp(text, L"2026-06-09") == 0);
}

static void make_test_dir(wchar_t path[TMS_PATH_CAP])
{
    wchar_t temp[TMS_PATH_CAP];
    DWORD length = GetTempPathW(TMS_PATH_CAP, temp);
    CHECK(length > 0 && length < TMS_PATH_CAP);
    swprintf(path, TMS_PATH_CAP, L"%lsTmsTests_%lu_%llu",
             temp, (unsigned long)GetCurrentProcessId(),
             (unsigned long long)GetTickCount64());
    CHECK(CreateDirectoryW(path, NULL));
}

static Tool sample_tool(const wchar_t *id)
{
    Tool tool;
    memset(&tool, 0, sizeof(tool));
    wcsncpy(tool.id, id, TMS_TEXT_SMALL - 1);
    wcscpy(tool.name, L"测试扭力扳手");
    wcscpy(tool.type, L"装配工具");
    tool.available = 10;
    tool.state = TOOL_STATE_NORMAL;
    wcscpy(tool.location, L"A区-01");
    tool.unit_price = 100.0;
    tool.safety_stock = 3;
    return tool;
}

static void test_business_and_storage(void)
{
    AppData app;
    AppData loaded;
    wchar_t directory[TMS_PATH_CAP];
    wchar_t csv[TMS_PATH_CAP];
    Tool tool;
    Tool replacement;
    BorrowRecord *record;
    TmsStats stats;
    uint64_t record_id = 0;
    int archived = 0;
    int used_backup = 0;
    FILE *file;

    make_test_dir(directory);
    tms_init(&app);
    CHECK(tms_set_base_dir(&app, directory) == TMS_OK);
    CHECK(tms_load(&app, NULL) == TMS_OK);
    CHECK(tms_login(&app, L"admin", L"wrong") == TMS_ERR_AUTH);
    CHECK(tms_login(&app, L"admin", L"admin123") == TMS_OK);

    tool = sample_tool(L"T-001");
    CHECK(tms_add_tool(&app, &tool) == TMS_OK);
    CHECK(tms_add_tool(&app, &tool) == TMS_ERR_DUPLICATE);
    CHECK(tms_create_user(&app, L"worker", L"worker123", ROLE_OPERATOR) == TMS_OK);

    tms_logout(&app);
    CHECK(tms_login(&app, L"worker", L"worker123") == TMS_OK);
    replacement = tool;
    wcscpy(replacement.name, L"无权限修改");
    CHECK(tms_update_tool(&app, tool.id, &replacement) == TMS_ERR_PERMISSION);
    CHECK(tms_borrow_tool(&app, tool.id, L"张三", 11,
                          (TmsDate){2026, 6, 1}, (TmsDate){2026, 6, 8},
                          &record_id) == TMS_ERR_STOCK);
    CHECK(tms_borrow_tool(&app, tool.id, L"张三", 4,
                          (TmsDate){2026, 6, 1}, (TmsDate){2026, 6, 8},
                          &record_id) == TMS_OK);
    CHECK(record_id == 1);
    CHECK(tms_find_tool(&app, tool.id)->available == 6);
    CHECK(tms_find_tool(&app, tool.id)->borrowed == 4);
    CHECK(tms_return_tool(&app, record_id, 2, 1,
                          (TmsDate){2026, 6, 5}) == TMS_OK);
    record = tms_find_record(&app, record_id);
    CHECK(record != NULL && record->state == BORROW_PARTIAL);
    CHECK(tms_find_tool(&app, tool.id)->available == 7);
    CHECK(tms_find_tool(&app, tool.id)->borrowed == 2);
    CHECK(tms_find_tool(&app, tool.id)->damaged == 1);
    CHECK(tms_return_tool(&app, record_id, 2, 0,
                          (TmsDate){2026, 6, 6}) == TMS_OK);
    CHECK(record->state == BORROW_RETURNED);
    CHECK(tms_return_tool(&app, record_id, 1, 0,
                          (TmsDate){2026, 6, 7}) == TMS_ERR_STATE);

    stats = tms_calculate_stats(&app);
    CHECK(stats.total_units == 10);
    CHECK(stats.available_units == 9);
    CHECK(stats.borrowed_units == 0);
    CHECK(stats.damaged_units == 1);
    CHECK(stats.total_value == 1000.0);

    swprintf(csv, TMS_PATH_CAP, L"%ls\\exports\\test_tools.csv", directory);
    CHECK(tms_export_tools_csv(&app, csv) == TMS_OK);
    CHECK(GetFileAttributesW(csv) != INVALID_FILE_ATTRIBUTES);

    tms_logout(&app);
    CHECK(tms_login(&app, L"admin", L"admin123") == TMS_OK);
    CHECK(tms_delete_or_archive_tool(&app, tool.id, &archived) == TMS_OK);
    CHECK(archived == 1 && tms_find_tool(&app, tool.id)->archived);
    CHECK(tms_save(&app) == TMS_OK);

    tms_init(&loaded);
    CHECK(tms_set_base_dir(&loaded, directory) == TMS_OK);
    CHECK(tms_load(&loaded, &used_backup) == TMS_OK);
    CHECK(!used_backup);
    CHECK(tms_find_tool(&loaded, tool.id) != NULL);
    CHECK(tms_find_record(&loaded, record_id) != NULL);
    CHECK(loaded.next_record_id == 2);
    tms_free(&loaded);

    swprintf(csv, TMS_PATH_CAP, L"%ls\\data\\state.bin", directory);
    file = _wfopen(csv, L"r+b");
    CHECK(file != NULL);
    if (file != NULL) {
        fputc('X', file);
        fclose(file);
    }
    tms_init(&loaded);
    CHECK(tms_set_base_dir(&loaded, directory) == TMS_OK);
    CHECK(tms_load(&loaded, &used_backup) == TMS_OK);
    CHECK(used_backup == 1);
    CHECK(tms_find_tool(&loaded, tool.id) != NULL);
    tms_free(&loaded);
    tms_free(&app);
}

static void test_prediction(void)
{
    AppData app;
    wchar_t directory[TMS_PATH_CAP];
    DemandForecast forecast;
    MlpModel model;
    TmsResult result;
    make_test_dir(directory);
    tms_init(&app);
    CHECK(tms_set_base_dir(&app, directory) == TMS_OK);
    CHECK(tms_load(&app, NULL) == TMS_OK);
    CHECK(tms_login(&app, L"admin", L"admin123") == TMS_OK);
    CHECK(tms_seed_demo_data(&app) == TMS_OK);
    result = tms_forecast_demand(&app, L"T001", &forecast);
    CHECK(result == TMS_OK);
    CHECK(!forecast.used_mlp);
    result = tms_train_forecast_model(&app, L"T001", 600);
    CHECK(result == TMS_OK);
    result = tms_forecast_demand(&app, L"T001", &forecast);
    CHECK(result == TMS_OK);
    CHECK(forecast.used_mlp);
    CHECK(forecast.suggested_safety_stock >= 0);
    tms_mlp_reset(&model, 12345);
    CHECK(tms_mlp_gradient_check(&model) < 1e-3);
    tms_free(&app);
}

int main(void)
{
    SetConsoleOutputCP(CP_UTF8);
    test_dates();
    test_business_and_storage();
    test_prediction();
    if (failures == 0) {
        printf("All core tests passed.\n");
        return 0;
    }
    printf("%d test(s) failed.\n", failures);
    return 1;
}
