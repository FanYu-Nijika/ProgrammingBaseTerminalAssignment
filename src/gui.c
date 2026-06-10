#include "tms.h"

#include <commctrl.h>
#include <commdlg.h>
#include <math.h>
#include <shellapi.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <wctype.h>
#include <windowsx.h>

#define APP_CLASS L"TmsMainWindow"
#define LOGIN_CLASS L"TmsLoginWindow"
#define FORM_CLASS L"TmsFormWindow"
#define CHART_CLASS L"TmsChartWindow"
#define CONTENT_CLASS L"TmsContentWindow"

#define COLOR_NAV RGB(28, 38, 56)
#define COLOR_NAV_ACTIVE RGB(42, 112, 213)
#define COLOR_BG RGB(244, 247, 251)
#define COLOR_CARD RGB(255, 255, 255)
#define COLOR_TEXT RGB(31, 41, 55)
#define COLOR_MUTED RGB(107, 114, 128)
#define COLOR_GREEN RGB(16, 155, 105)
#define COLOR_RED RGB(220, 68, 68)
#define COLOR_ORANGE RGB(238, 143, 35)

enum {
    ID_LOGIN_USER = 100,
    ID_LOGIN_PASSWORD,
    ID_LOGIN_BUTTON,
    ID_NAV_DASHBOARD = 200,
    ID_NAV_TOOLS,
    ID_NAV_RECORDS,
    ID_NAV_FORECAST,
    ID_NAV_USERS,
    ID_NAV_LOGOUT,
    ID_DASH_EXPORT = 260,
    ID_TOOL_ID_FILTER = 300,
    ID_TOOL_NAME_FILTER,
    ID_TOOL_TYPE_FILTER,
    ID_TOOL_SEARCH,
    ID_TOOL_RESET,
    ID_TOOL_ADD,
    ID_TOOL_EDIT,
    ID_TOOL_DELETE,
    ID_TOOL_EXPORT,
    ID_TOOL_LIST,
    ID_RECORD_TOOL_FILTER = 400,
    ID_RECORD_BORROWER_FILTER,
    ID_RECORD_STATE_FILTER,
    ID_RECORD_SEARCH,
    ID_RECORD_RESET,
    ID_RECORD_BORROW,
    ID_RECORD_RETURN,
    ID_RECORD_EXPORT,
    ID_RECORD_LIST,
    ID_FORECAST_TOOL = 500,
    ID_FORECAST_RUN,
    ID_FORECAST_TRAIN,
    ID_FORECAST_STATUS,
    ID_FORECAST_CHART,
    ID_USER_LIST = 600,
    ID_USER_ADD,
    ID_USER_TOGGLE,
    ID_USER_PASSWORD,
    ID_FORM_OK = 700,
    ID_FORM_CANCEL
};

typedef enum Page {
    PAGE_DASHBOARD = 0,
    PAGE_TOOLS,
    PAGE_RECORDS,
    PAGE_FORECAST,
    PAGE_USERS
} Page;

typedef struct FormState {
    const wchar_t *title;
    const wchar_t **labels;
    wchar_t (*values)[TMS_TEXT_LARGE];
    int count;
    unsigned password_mask;
    int result;
    HWND owner;
    HWND edits[12];
} FormState;

typedef struct LoginState {
    AppData *app;
    int result;
} LoginState;

typedef struct GuiState {
    AppData app;
    HINSTANCE instance;
    HWND main_window;
    HWND content;
    HWND list;
    HWND chart;
    HWND status;
    HFONT font;
    HFONT font_bold;
    HFONT font_title;
    HBRUSH background_brush;
    Page page;
    ToolFilter tool_filter;
    RecordFilter record_filter;
    DemandForecast forecast;
    int has_forecast;
} GuiState;

static GuiState g_gui;

static void set_font(HWND window, HFONT font)
{
    SendMessageW(window, WM_SETFONT, (WPARAM)font, TRUE);
}

static HWND make_control(DWORD ex_style, const wchar_t *class_name,
                         const wchar_t *text, DWORD style,
                         int x, int y, int width, int height,
                         HWND parent, int id, HFONT font)
{
    HWND control = CreateWindowExW(ex_style, class_name, text, style,
                                   x, y, width, height, parent,
                                   (HMENU)(INT_PTR)id, g_gui.instance, NULL);
    if (control != NULL && font != NULL) {
        set_font(control, font);
    }
    return control;
}

static HWND make_label(HWND parent, const wchar_t *text,
                       int x, int y, int width, int height, HFONT font)
{
    return make_control(0, L"STATIC", text, WS_CHILD | WS_VISIBLE | SS_LEFT,
                        x, y, width, height, parent, 0, font);
}

static HWND make_button(HWND parent, const wchar_t *text, int id,
                        int x, int y, int width, int height)
{
    return make_control(0, L"BUTTON", text,
                        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
                        x, y, width, height, parent, id, g_gui.font);
}

static HWND make_edit(HWND parent, const wchar_t *text, int id,
                      int x, int y, int width, int height, DWORD extra_style)
{
    return make_control(WS_EX_CLIENTEDGE, L"EDIT", text,
                        WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL | extra_style,
                        x, y, width, height, parent, id, g_gui.font);
}

static void center_window(HWND window, HWND owner)
{
    RECT window_rect;
    RECT owner_rect;
    int x;
    int y;
    GetWindowRect(window, &window_rect);
    if (owner != NULL) {
        GetWindowRect(owner, &owner_rect);
    } else {
        owner_rect.left = 0;
        owner_rect.top = 0;
        owner_rect.right = GetSystemMetrics(SM_CXSCREEN);
        owner_rect.bottom = GetSystemMetrics(SM_CYSCREEN);
    }
    x = owner_rect.left + ((owner_rect.right - owner_rect.left) -
                           (window_rect.right - window_rect.left)) / 2;
    y = owner_rect.top + ((owner_rect.bottom - owner_rect.top) -
                          (window_rect.bottom - window_rect.top)) / 2;
    SetWindowPos(window, NULL, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER);
}

static void show_error(HWND owner, TmsResult result)
{
    MessageBoxW(owner, tms_result_message(result), L"操作未完成",
                MB_OK | MB_ICONWARNING);
}

static int parse_int(const wchar_t *text, int minimum, int maximum, int *value)
{
    wchar_t *end;
    long parsed;
    if (text == NULL || text[0] == L'\0') {
        return 0;
    }
    parsed = wcstol(text, &end, 10);
    while (*end != L'\0' && iswspace(*end)) {
        ++end;
    }
    if (*end != L'\0' || parsed < minimum || parsed > maximum) {
        return 0;
    }
    *value = (int)parsed;
    return 1;
}

static int parse_u64(const wchar_t *text, uint64_t *value)
{
    wchar_t *end;
    unsigned long long parsed;
    if (text == NULL || text[0] == L'\0') {
        return 0;
    }
    parsed = wcstoull(text, &end, 10);
    while (*end != L'\0' && iswspace(*end)) {
        ++end;
    }
    if (*end != L'\0' || parsed == 0) {
        return 0;
    }
    *value = (uint64_t)parsed;
    return 1;
}

static int parse_double_value(const wchar_t *text, double minimum, double *value)
{
    wchar_t *end;
    double parsed;
    if (text == NULL || text[0] == L'\0') {
        return 0;
    }
    parsed = wcstod(text, &end);
    while (*end != L'\0' && iswspace(*end)) {
        ++end;
    }
    if (*end != L'\0' || !isfinite(parsed) || parsed < minimum) {
        return 0;
    }
    *value = parsed;
    return 1;
}

static LRESULT CALLBACK form_proc(HWND window, UINT message,
                                  WPARAM w_param, LPARAM l_param)
{
    FormState *state = (FormState *)GetWindowLongPtrW(window, GWLP_USERDATA);
    switch (message) {
    case WM_NCCREATE:
        state = (FormState *)((CREATESTRUCTW *)l_param)->lpCreateParams;
        SetWindowLongPtrW(window, GWLP_USERDATA, (LONG_PTR)state);
        return TRUE;
    case WM_CREATE:
        if (state != NULL) {
            int i;
            for (i = 0; i < state->count; ++i) {
                make_label(window, state->labels[i], 24, 24 + i * 48,
                           125, 26, g_gui.font);
                state->edits[i] = make_edit(window, state->values[i], 800 + i,
                                            154, 20 + i * 48, 270, 30,
                                            (state->password_mask & (1U << i))
                                                ? ES_PASSWORD : 0);
            }
            make_button(window, L"确定", ID_FORM_OK, 238,
                        32 + state->count * 48, 88, 34);
            make_button(window, L"取消", ID_FORM_CANCEL, 336,
                        32 + state->count * 48, 88, 34);
            if (state->count > 0) {
                SetFocus(state->edits[0]);
            }
        }
        return 0;
    case WM_COMMAND:
        if (state == NULL) {
            break;
        }
        if (LOWORD(w_param) == ID_FORM_OK) {
            int i;
            for (i = 0; i < state->count; ++i) {
                GetWindowTextW(state->edits[i], state->values[i], TMS_TEXT_LARGE);
            }
            state->result = 1;
            DestroyWindow(window);
            return 0;
        }
        if (LOWORD(w_param) == ID_FORM_CANCEL) {
            DestroyWindow(window);
            return 0;
        }
        break;
    case WM_CLOSE:
        DestroyWindow(window);
        return 0;
    case WM_DESTROY:
        if (state != NULL && state->owner != NULL) {
            EnableWindow(state->owner, TRUE);
            SetActiveWindow(state->owner);
        }
        return 0;
    default:
        break;
    }
    return DefWindowProcW(window, message, w_param, l_param);
}

static int show_form(HWND owner, const wchar_t *title, const wchar_t **labels,
                     wchar_t values[][TMS_TEXT_LARGE], int count,
                     unsigned password_mask)
{
    FormState state;
    HWND window;
    MSG message;
    memset(&state, 0, sizeof(state));
    state.title = title;
    state.labels = labels;
    state.values = values;
    state.count = count;
    state.password_mask = password_mask;
    state.owner = owner;
    window = CreateWindowExW(WS_EX_DLGMODALFRAME, FORM_CLASS, title,
                             WS_POPUP | WS_CAPTION | WS_SYSMENU,
                             CW_USEDEFAULT, CW_USEDEFAULT, 470,
                             120 + count * 48, owner, NULL,
                             g_gui.instance, &state);
    if (window == NULL) {
        return 0;
    }
    EnableWindow(owner, FALSE);
    center_window(window, owner);
    ShowWindow(window, SW_SHOW);
    UpdateWindow(window);
    while (IsWindow(window) && GetMessageW(&message, NULL, 0, 0) > 0) {
        if (!IsDialogMessageW(window, &message)) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
    }
    return state.result;
}

static LRESULT CALLBACK login_proc(HWND window, UINT message,
                                   WPARAM w_param, LPARAM l_param)
{
    LoginState *state = (LoginState *)GetWindowLongPtrW(window, GWLP_USERDATA);
    switch (message) {
    case WM_NCCREATE:
        state = (LoginState *)((CREATESTRUCTW *)l_param)->lpCreateParams;
        SetWindowLongPtrW(window, GWLP_USERDATA, (LONG_PTR)state);
        return TRUE;
    case WM_CREATE:
        make_label(window, L"工厂工具管理信息系统", 62, 38, 360, 42, g_gui.font_title);
        make_label(window, L"安全登录", 62, 88, 200, 28, g_gui.font_bold);
        make_label(window, L"用户名", 62, 139, 88, 24, g_gui.font);
        make_edit(window, L"admin", ID_LOGIN_USER, 62, 165, 350, 34, 0);
        make_label(window, L"密码", 62, 214, 88, 24, g_gui.font);
        make_edit(window, L"", ID_LOGIN_PASSWORD, 62, 240, 350, 34, ES_PASSWORD);
        make_button(window, L"登录", ID_LOGIN_BUTTON, 62, 302, 350, 40);
        make_label(window, L"首次运行默认账号：admin / admin123", 62, 359,
                   350, 24, g_gui.font);
        SetFocus(GetDlgItem(window, ID_LOGIN_PASSWORD));
        return 0;
    case WM_COMMAND:
        if (LOWORD(w_param) == ID_LOGIN_BUTTON && state != NULL) {
            wchar_t username[TMS_TEXT_SMALL];
            wchar_t password[TMS_TEXT_LARGE];
            TmsResult result;
            GetWindowTextW(GetDlgItem(window, ID_LOGIN_USER),
                           username, TMS_TEXT_SMALL);
            GetWindowTextW(GetDlgItem(window, ID_LOGIN_PASSWORD),
                           password, TMS_TEXT_LARGE);
            result = tms_login(state->app, username, password);
            SecureZeroMemory(password, sizeof(password));
            if (result == TMS_OK) {
                state->result = 1;
                DestroyWindow(window);
            } else {
                show_error(window, result);
                SetWindowTextW(GetDlgItem(window, ID_LOGIN_PASSWORD), L"");
            }
            return 0;
        }
        break;
    case WM_CLOSE:
        DestroyWindow(window);
        return 0;
    default:
        break;
    }
    return DefWindowProcW(window, message, w_param, l_param);
}

static int show_login(AppData *app)
{
    LoginState state;
    HWND window;
    MSG message;
    memset(&state, 0, sizeof(state));
    state.app = app;
    window = CreateWindowExW(WS_EX_DLGMODALFRAME, LOGIN_CLASS,
                             L"登录 - 工厂工具管理信息系统",
                             WS_POPUP | WS_CAPTION | WS_SYSMENU,
                             CW_USEDEFAULT, CW_USEDEFAULT, 490, 445,
                             NULL, NULL, g_gui.instance, &state);
    if (window == NULL) {
        return 0;
    }
    center_window(window, NULL);
    ShowWindow(window, SW_SHOW);
    UpdateWindow(window);
    while (IsWindow(window) && GetMessageW(&message, NULL, 0, 0) > 0) {
        if (!IsDialogMessageW(window, &message)) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
    }
    return state.result;
}

static void destroy_content(void)
{
    HWND child;
    if (g_gui.content == NULL) {
        return;
    }
    while ((child = GetWindow(g_gui.content, GW_CHILD)) != NULL) {
        DestroyWindow(child);
    }
    g_gui.list = NULL;
    g_gui.chart = NULL;
    g_gui.status = NULL;
}

static void list_add_column(HWND list, int index, int width, const wchar_t *text)
{
    LVCOLUMNW column;
    memset(&column, 0, sizeof(column));
    column.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_SUBITEM;
    column.pszText = (LPWSTR)text;
    column.cx = width;
    column.iSubItem = index;
    ListView_InsertColumn(list, index, &column);
}

static void list_set_text(HWND list, int row, int column, const wchar_t *text)
{
    if (column == 0) {
        LVITEMW item;
        memset(&item, 0, sizeof(item));
        item.mask = LVIF_TEXT;
        item.iItem = row;
        item.pszText = (LPWSTR)text;
        ListView_InsertItem(list, &item);
    } else {
        ListView_SetItemText(list, row, column, (LPWSTR)text);
    }
}

static int selected_list_text(HWND list, int column,
                              wchar_t *buffer, int capacity)
{
    int selected = ListView_GetNextItem(list, -1, LVNI_SELECTED);
    if (selected < 0) {
        return 0;
    }
    ListView_GetItemText(list, selected, column, buffer, capacity);
    return buffer[0] != L'\0';
}

static int add_tool_row(const Tool *tool, void *context)
{
    HWND list = (HWND)context;
    int row = ListView_GetItemCount(list);
    wchar_t number[64];
    list_set_text(list, row, 0, tool->id);
    list_set_text(list, row, 1, tool->name);
    list_set_text(list, row, 2, tool->type);
    swprintf(number, 64, L"%d", tool->available);
    list_set_text(list, row, 3, number);
    swprintf(number, 64, L"%d", tool->borrowed);
    list_set_text(list, row, 4, number);
    swprintf(number, 64, L"%d", tool->damaged);
    list_set_text(list, row, 5, number);
    list_set_text(list, row, 6, tms_tool_state_text(tool->state));
    list_set_text(list, row, 7, tool->location);
    swprintf(number, 64, L"%.2f", tool->unit_price);
    list_set_text(list, row, 8, number);
    swprintf(number, 64, L"%d", tool->safety_stock);
    list_set_text(list, row, 9, number);
    list_set_text(list, row, 10, tool->archived ? L"是" : L"否");
    return 1;
}

static void refresh_tools(void)
{
    if (g_gui.list == NULL) {
        return;
    }
    ListView_DeleteAllItems(g_gui.list);
    tms_visit_tools(&g_gui.app, &g_gui.tool_filter, add_tool_row, g_gui.list);
}

static int add_record_row(const BorrowRecord *record, void *context)
{
    HWND list = (HWND)context;
    int row = ListView_GetItemCount(list);
    wchar_t buffer[64];
    swprintf(buffer, 64, L"%llu", (unsigned long long)record->id);
    list_set_text(list, row, 0, buffer);
    list_set_text(list, row, 1, record->tool_id);
    list_set_text(list, row, 2, record->borrower);
    tms_date_format(record->borrow_date, buffer, 64);
    list_set_text(list, row, 3, buffer);
    tms_date_format(record->due_date, buffer, 64);
    list_set_text(list, row, 4, buffer);
    tms_date_format(record->return_date, buffer, 64);
    list_set_text(list, row, 5, buffer);
    swprintf(buffer, 64, L"%d", record->quantity);
    list_set_text(list, row, 6, buffer);
    swprintf(buffer, 64, L"%d", record->returned_quantity);
    list_set_text(list, row, 7, buffer);
    swprintf(buffer, 64, L"%d", record->damaged_quantity);
    list_set_text(list, row, 8, buffer);
    list_set_text(list, row, 9, tms_borrow_state_text(record->state));
    list_set_text(list, row, 10,
                  tms_record_is_overdue(record, tms_today()) ? L"是" : L"否");
    list_set_text(list, row, 11, record->operator_name);
    return 1;
}

static void refresh_records(void)
{
    if (g_gui.list == NULL) {
        return;
    }
    ListView_DeleteAllItems(g_gui.list);
    tms_visit_records(&g_gui.app, &g_gui.record_filter, add_record_row, g_gui.list);
}

static void create_list_style(HWND list)
{
    ListView_SetExtendedListViewStyle(list,
        LVS_EX_FULLROWSELECT | LVS_EX_GRIDLINES | LVS_EX_DOUBLEBUFFER);
    set_font(list, g_gui.font);
}

static void create_dashboard(void)
{
    make_label(g_gui.content, L"运营仪表盘", 28, 20, 300, 38, g_gui.font_title);
    make_label(g_gui.content, L"库存、借用和预警信息实时汇总", 30, 61,
               400, 25, g_gui.font);
    make_button(g_gui.content, L"导出统计 CSV", ID_DASH_EXPORT,
                850, 28, 120, 34);
    g_gui.chart = make_control(0, CHART_CLASS, L"",
                               WS_CHILD | WS_VISIBLE,
                               24, 100, 1000, 620, g_gui.content,
                               ID_FORECAST_CHART, NULL);
}

static void create_tools_page(void)
{
    make_label(g_gui.content, L"工具信息管理", 28, 20, 300, 38, g_gui.font_title);
    make_label(g_gui.content, L"编号", 28, 75, 50, 25, g_gui.font);
    make_edit(g_gui.content, g_gui.tool_filter.id, ID_TOOL_ID_FILTER,
              76, 70, 130, 30, 0);
    make_label(g_gui.content, L"名称", 222, 75, 50, 25, g_gui.font);
    make_edit(g_gui.content, g_gui.tool_filter.name, ID_TOOL_NAME_FILTER,
              270, 70, 155, 30, 0);
    make_label(g_gui.content, L"类型", 440, 75, 50, 25, g_gui.font);
    make_edit(g_gui.content, g_gui.tool_filter.type, ID_TOOL_TYPE_FILTER,
              488, 70, 150, 30, 0);
    make_button(g_gui.content, L"查询", ID_TOOL_SEARCH, 652, 69, 72, 32);
    make_button(g_gui.content, L"重置", ID_TOOL_RESET, 732, 69, 72, 32);
    make_button(g_gui.content, L"新增", ID_TOOL_ADD, 28, 114, 78, 34);
    make_button(g_gui.content, L"修改", ID_TOOL_EDIT, 114, 114, 78, 34);
    make_button(g_gui.content, L"删除/归档", ID_TOOL_DELETE, 200, 114, 105, 34);
    make_button(g_gui.content, L"导出 CSV", ID_TOOL_EXPORT, 313, 114, 96, 34);
    g_gui.list = make_control(WS_EX_CLIENTEDGE, WC_LISTVIEWW, L"",
                              WS_CHILD | WS_VISIBLE | LVS_REPORT | LVS_SINGLESEL |
                              WS_TABSTOP, 28, 162, 1040, 530,
                              g_gui.content, ID_TOOL_LIST, NULL);
    create_list_style(g_gui.list);
    list_add_column(g_gui.list, 0, 88, L"编号");
    list_add_column(g_gui.list, 1, 145, L"名称");
    list_add_column(g_gui.list, 2, 105, L"类型");
    list_add_column(g_gui.list, 3, 58, L"可用");
    list_add_column(g_gui.list, 4, 58, L"借出");
    list_add_column(g_gui.list, 5, 58, L"损坏");
    list_add_column(g_gui.list, 6, 88, L"状态");
    list_add_column(g_gui.list, 7, 110, L"位置");
    list_add_column(g_gui.list, 8, 82, L"单价");
    list_add_column(g_gui.list, 9, 82, L"安全库存");
    list_add_column(g_gui.list, 10, 58, L"归档");
    refresh_tools();
}

static void create_records_page(void)
{
    HWND combo;
    make_label(g_gui.content, L"工具借还管理", 28, 20, 300, 38, g_gui.font_title);
    make_label(g_gui.content, L"工具编号", 28, 75, 72, 25, g_gui.font);
    make_edit(g_gui.content, g_gui.record_filter.tool_id, ID_RECORD_TOOL_FILTER,
              103, 70, 130, 30, 0);
    make_label(g_gui.content, L"借用人", 247, 75, 60, 25, g_gui.font);
    make_edit(g_gui.content, g_gui.record_filter.borrower, ID_RECORD_BORROWER_FILTER,
              307, 70, 145, 30, 0);
    make_label(g_gui.content, L"状态", 466, 75, 48, 25, g_gui.font);
    combo = make_control(WS_EX_CLIENTEDGE, WC_COMBOBOXW, L"",
                         WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_TABSTOP,
                         514, 70, 140, 180, g_gui.content,
                         ID_RECORD_STATE_FILTER, g_gui.font);
    ComboBox_AddString(combo, L"全部状态");
    ComboBox_AddString(combo, L"已借");
    ComboBox_AddString(combo, L"部分归还");
    ComboBox_AddString(combo, L"已还");
    ComboBox_SetCurSel(combo, g_gui.record_filter.state + 1);
    make_button(g_gui.content, L"查询", ID_RECORD_SEARCH, 668, 69, 72, 32);
    make_button(g_gui.content, L"重置", ID_RECORD_RESET, 748, 69, 72, 32);
    make_button(g_gui.content, L"办理借用", ID_RECORD_BORROW, 28, 114, 96, 34);
    make_button(g_gui.content, L"办理归还", ID_RECORD_RETURN, 132, 114, 96, 34);
    make_button(g_gui.content, L"导出 CSV", ID_RECORD_EXPORT, 236, 114, 96, 34);
    g_gui.list = make_control(WS_EX_CLIENTEDGE, WC_LISTVIEWW, L"",
                              WS_CHILD | WS_VISIBLE | LVS_REPORT | LVS_SINGLESEL |
                              WS_TABSTOP, 28, 162, 1040, 530,
                              g_gui.content, ID_RECORD_LIST, NULL);
    create_list_style(g_gui.list);
    list_add_column(g_gui.list, 0, 78, L"记录号");
    list_add_column(g_gui.list, 1, 86, L"工具编号");
    list_add_column(g_gui.list, 2, 90, L"借用人");
    list_add_column(g_gui.list, 3, 100, L"借用日期");
    list_add_column(g_gui.list, 4, 100, L"应还日期");
    list_add_column(g_gui.list, 5, 100, L"归还日期");
    list_add_column(g_gui.list, 6, 68, L"借用数");
    list_add_column(g_gui.list, 7, 68, L"已还数");
    list_add_column(g_gui.list, 8, 68, L"损坏数");
    list_add_column(g_gui.list, 9, 90, L"状态");
    list_add_column(g_gui.list, 10, 58, L"逾期");
    list_add_column(g_gui.list, 11, 90, L"经办人");
    refresh_records();
}

static void create_forecast_page(void)
{
    make_label(g_gui.content, L"智能需求预测", 28, 20, 300, 38, g_gui.font_title);
    make_label(g_gui.content,
               L"纯 C 实现 6→12→6→1 MLP，包含反向传播、梯度检查、裁剪与早停",
               30, 61, 700, 25, g_gui.font);
    make_label(g_gui.content, L"工具编号", 30, 110, 75, 26, g_gui.font);
    make_edit(g_gui.content, g_gui.forecast.tool_id, ID_FORECAST_TOOL,
              110, 105, 180, 32, 0);
    make_button(g_gui.content, L"预测未来四周", ID_FORECAST_RUN,
                306, 104, 130, 34);
    make_button(g_gui.content, L"训练 MLP", ID_FORECAST_TRAIN,
                446, 104, 108, 34);
    g_gui.status = make_label(g_gui.content,
                              g_gui.has_forecast ? g_gui.forecast.message :
                              L"输入工具编号。历史样本不足时自动使用加权移动平均。",
                              30, 153, 930, 30, g_gui.font_bold);
    g_gui.chart = make_control(0, CHART_CLASS, L"",
                               WS_CHILD | WS_VISIBLE, 28, 195, 1000, 490,
                               g_gui.content, ID_FORECAST_CHART, NULL);
}

static int add_user_row(const User *user, HWND list)
{
    int row = ListView_GetItemCount(list);
    list_set_text(list, row, 0, user->username);
    list_set_text(list, row, 1, tms_role_text(user->role));
    list_set_text(list, row, 2, user->enabled ? L"启用" : L"停用");
    return 1;
}

static void refresh_users(void)
{
    UserNode *node;
    if (g_gui.list == NULL) {
        return;
    }
    ListView_DeleteAllItems(g_gui.list);
    for (node = g_gui.app.users; node != NULL; node = node->next) {
        add_user_row(&node->value, g_gui.list);
    }
}

static void create_users_page(void)
{
    make_label(g_gui.content, L"用户与权限", 28, 20, 300, 38, g_gui.font_title);
    make_label(g_gui.content, L"管理员维护账号；操作员可办理借还与查询",
               30, 61, 500, 25, g_gui.font);
    make_button(g_gui.content, L"新增用户", ID_USER_ADD, 28, 105, 96, 34);
    make_button(g_gui.content, L"启用/停用", ID_USER_TOGGLE, 132, 105, 104, 34);
    make_button(g_gui.content, L"重置密码", ID_USER_PASSWORD, 244, 105, 96, 34);
    g_gui.list = make_control(WS_EX_CLIENTEDGE, WC_LISTVIEWW, L"",
                              WS_CHILD | WS_VISIBLE | LVS_REPORT | LVS_SINGLESEL,
                              28, 155, 650, 450, g_gui.content,
                              ID_USER_LIST, NULL);
    create_list_style(g_gui.list);
    list_add_column(g_gui.list, 0, 220, L"用户名");
    list_add_column(g_gui.list, 1, 180, L"角色");
    list_add_column(g_gui.list, 2, 160, L"状态");
    refresh_users();
}

static void show_page(Page page)
{
    g_gui.page = page;
    destroy_content();
    if (page == PAGE_DASHBOARD) {
        create_dashboard();
    } else if (page == PAGE_TOOLS) {
        create_tools_page();
    } else if (page == PAGE_RECORDS) {
        create_records_page();
    } else if (page == PAGE_FORECAST) {
        create_forecast_page();
    } else {
        create_users_page();
    }
    InvalidateRect(g_gui.main_window, NULL, TRUE);
}

static void get_export_path(const wchar_t *name, wchar_t *path, size_t capacity)
{
    SYSTEMTIME now;
    GetLocalTime(&now);
    _snwprintf(path, capacity, L"%ls\\exports\\%ls_%04u%02u%02u_%02u%02u%02u.csv",
               g_gui.app.base_dir, name, now.wYear, now.wMonth, now.wDay,
               now.wHour, now.wMinute, now.wSecond);
    path[capacity - 1] = L'\0';
}

static void do_add_tool(HWND owner)
{
    static const wchar_t *labels[] = {
        L"工具编号", L"工具名称", L"工具类型", L"可用库存",
        L"存放位置", L"工具单价", L"安全库存", L"状态(0正常/1停用)"
    };
    wchar_t values[8][TMS_TEXT_LARGE] = {
        L"", L"", L"", L"0", L"", L"0.00", L"0", L"0"
    };
    Tool tool;
    int state;
    TmsResult result;
    if (!show_form(owner, L"新增工具", labels, values, 8, 0)) {
        return;
    }
    memset(&tool, 0, sizeof(tool));
    wcsncpy(tool.id, values[0], TMS_TEXT_SMALL - 1);
    wcsncpy(tool.name, values[1], TMS_TEXT_MEDIUM - 1);
    wcsncpy(tool.type, values[2], TMS_TEXT_MEDIUM - 1);
    wcsncpy(tool.location, values[4], TMS_TEXT_MEDIUM - 1);
    if (!parse_int(values[3], 0, 100000000, &tool.available) ||
        !parse_double_value(values[5], 0.0, &tool.unit_price) ||
        !parse_int(values[6], 0, 100000000, &tool.safety_stock) ||
        !parse_int(values[7], 0, 1, &state)) {
        show_error(owner, TMS_ERR_INVALID);
        return;
    }
    tool.state = (ToolState)state;
    result = tms_add_tool(&g_gui.app, &tool);
    if (result != TMS_OK) {
        show_error(owner, result);
    } else {
        refresh_tools();
    }
}

static void do_edit_tool(HWND owner)
{
    static const wchar_t *labels[] = {
        L"工具名称", L"工具类型", L"可用库存", L"损坏数量",
        L"存放位置", L"工具单价", L"安全库存", L"状态(0正常/1停用)"
    };
    wchar_t id[TMS_TEXT_SMALL];
    wchar_t values[8][TMS_TEXT_LARGE];
    Tool *tool;
    Tool replacement;
    int state;
    TmsResult result;
    if (!selected_list_text(g_gui.list, 0, id, TMS_TEXT_SMALL)) {
        MessageBoxW(owner, L"请先选择一项工具。", L"提示", MB_OK | MB_ICONINFORMATION);
        return;
    }
    tool = tms_find_tool(&g_gui.app, id);
    if (tool == NULL) {
        return;
    }
    memset(values, 0, sizeof(values));
    wcsncpy(values[0], tool->name, TMS_TEXT_LARGE - 1);
    wcsncpy(values[1], tool->type, TMS_TEXT_LARGE - 1);
    swprintf(values[2], TMS_TEXT_LARGE, L"%d", tool->available);
    swprintf(values[3], TMS_TEXT_LARGE, L"%d", tool->damaged);
    wcsncpy(values[4], tool->location, TMS_TEXT_LARGE - 1);
    swprintf(values[5], TMS_TEXT_LARGE, L"%.2f", tool->unit_price);
    swprintf(values[6], TMS_TEXT_LARGE, L"%d", tool->safety_stock);
    swprintf(values[7], TMS_TEXT_LARGE, L"%d", tool->state);
    if (!show_form(owner, L"修改工具", labels, values, 8, 0)) {
        return;
    }
    replacement = *tool;
    wcsncpy(replacement.name, values[0], TMS_TEXT_MEDIUM - 1);
    wcsncpy(replacement.type, values[1], TMS_TEXT_MEDIUM - 1);
    wcsncpy(replacement.location, values[4], TMS_TEXT_MEDIUM - 1);
    if (!parse_int(values[2], 0, 100000000, &replacement.available) ||
        !parse_int(values[3], 0, 100000000, &replacement.damaged) ||
        !parse_double_value(values[5], 0.0, &replacement.unit_price) ||
        !parse_int(values[6], 0, 100000000, &replacement.safety_stock) ||
        !parse_int(values[7], 0, 1, &state)) {
        show_error(owner, TMS_ERR_INVALID);
        return;
    }
    replacement.state = (ToolState)state;
    result = tms_update_tool(&g_gui.app, id, &replacement);
    if (result != TMS_OK) {
        show_error(owner, result);
    } else {
        refresh_tools();
    }
}

static void do_delete_tool(HWND owner)
{
    wchar_t id[TMS_TEXT_SMALL];
    wchar_t prompt[160];
    int archived = 0;
    TmsResult result;
    if (!selected_list_text(g_gui.list, 0, id, TMS_TEXT_SMALL)) {
        MessageBoxW(owner, L"请先选择一项工具。", L"提示", MB_OK | MB_ICONINFORMATION);
        return;
    }
    swprintf(prompt, 160, L"确定删除工具 %ls 吗？\n有历史记录时将改为归档。", id);
    if (MessageBoxW(owner, prompt, L"二次确认",
                    MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES) {
        return;
    }
    result = tms_delete_or_archive_tool(&g_gui.app, id, &archived);
    if (result != TMS_OK) {
        show_error(owner, result);
    } else {
        MessageBoxW(owner, archived ? L"工具已有历史记录，已安全归档。" :
                    L"工具已删除。", L"完成", MB_OK | MB_ICONINFORMATION);
        refresh_tools();
    }
}

static void do_borrow(HWND owner)
{
    static const wchar_t *labels[] = {
        L"工具编号", L"借用人", L"借用数量", L"借用日期", L"应还日期"
    };
    wchar_t values[5][TMS_TEXT_LARGE] = {{0}};
    wchar_t selected[TMS_TEXT_SMALL] = L"";
    wchar_t date[16];
    TmsDate today = tms_today();
    TmsDate borrow_date;
    TmsDate due_date;
    int quantity;
    uint64_t record_id;
    TmsResult result;
    if (g_gui.list != NULL) {
        selected_list_text(g_gui.list, 1, selected, TMS_TEXT_SMALL);
    }
    wcsncpy(values[0], selected, TMS_TEXT_LARGE - 1);
    wcscpy(values[2], L"1");
    tms_date_format(today, date, 16);
    wcscpy(values[3], date);
    wcscpy(values[4], date);
    if (!show_form(owner, L"办理借用", labels, values, 5, 0)) {
        return;
    }
    if (!parse_int(values[2], 1, 100000000, &quantity) ||
        !tms_date_parse(values[3], &borrow_date) ||
        !tms_date_parse(values[4], &due_date)) {
        show_error(owner, TMS_ERR_INVALID);
        return;
    }
    result = tms_borrow_tool(&g_gui.app, values[0], values[1], quantity,
                             borrow_date, due_date, &record_id);
    if (result != TMS_OK) {
        show_error(owner, result);
    } else {
        wchar_t message[96];
        swprintf(message, 96, L"借用成功，记录编号：%llu",
                 (unsigned long long)record_id);
        MessageBoxW(owner, message, L"完成", MB_OK | MB_ICONINFORMATION);
        refresh_records();
    }
}

static void do_return(HWND owner)
{
    static const wchar_t *labels[] = {
        L"记录编号(可空)", L"工具编号(备选)", L"归还数量",
        L"其中损坏", L"归还日期"
    };
    wchar_t values[5][TMS_TEXT_LARGE] = {{0}};
    wchar_t selected[64] = L"";
    wchar_t selected_tool[TMS_TEXT_SMALL] = L"";
    wchar_t date[16];
    uint64_t record_id;
    int quantity;
    int damaged;
    TmsDate return_date;
    TmsResult result;
    if (g_gui.list != NULL) {
        selected_list_text(g_gui.list, 0, selected, 64);
        selected_list_text(g_gui.list, 1, selected_tool, TMS_TEXT_SMALL);
    }
    wcsncpy(values[0], selected, TMS_TEXT_LARGE - 1);
    wcsncpy(values[1], selected_tool, TMS_TEXT_LARGE - 1);
    wcscpy(values[2], L"1");
    wcscpy(values[3], L"0");
    tms_date_format(tms_today(), date, 16);
    wcscpy(values[4], date);
    if (!show_form(owner, L"办理归还", labels, values, 5, 0)) {
        return;
    }
    if (!parse_int(values[2], 1, 100000000, &quantity) ||
        !parse_int(values[3], 0, quantity, &damaged) ||
        !tms_date_parse(values[4], &return_date) ||
        (values[0][0] == L'\0' && values[1][0] == L'\0')) {
        show_error(owner, TMS_ERR_INVALID);
        return;
    }
    if (values[0][0] != L'\0') {
        if (!parse_u64(values[0], &record_id)) {
            show_error(owner, TMS_ERR_INVALID);
            return;
        }
        result = tms_return_tool(&g_gui.app, record_id, quantity,
                                 damaged, return_date);
    } else {
        result = tms_return_tool_by_tool(&g_gui.app, values[1], quantity,
                                         damaged, return_date, &record_id);
    }
    if (result != TMS_OK) {
        show_error(owner, result);
    } else {
        refresh_records();
    }
}

static void do_add_user(HWND owner)
{
    static const wchar_t *labels[] = {L"用户名", L"初始密码", L"角色(1管理/2操作)"};
    wchar_t values[3][TMS_TEXT_LARGE] = {L"", L"", L"2"};
    int role;
    TmsResult result;
    if (!show_form(owner, L"新增用户", labels, values, 3, 1U << 1)) {
        return;
    }
    if (!parse_int(values[2], 1, 2, &role)) {
        show_error(owner, TMS_ERR_INVALID);
        return;
    }
    result = tms_create_user(&g_gui.app, values[0], values[1], (UserRole)role);
    SecureZeroMemory(values[1], sizeof(values[1]));
    if (result != TMS_OK) {
        show_error(owner, result);
    } else {
        refresh_users();
    }
}

static void do_toggle_user(HWND owner)
{
    wchar_t username[TMS_TEXT_SMALL];
    User *user;
    TmsResult result;
    if (!selected_list_text(g_gui.list, 0, username, TMS_TEXT_SMALL)) {
        MessageBoxW(owner, L"请先选择用户。", L"提示", MB_OK | MB_ICONINFORMATION);
        return;
    }
    user = tms_find_user(&g_gui.app, username);
    if (user == NULL) {
        return;
    }
    result = tms_set_user_enabled(&g_gui.app, username, !user->enabled);
    if (result != TMS_OK) {
        show_error(owner, result);
    } else {
        refresh_users();
    }
}

static void do_password(HWND owner)
{
    static const wchar_t *labels[] = {L"用户名", L"新密码"};
    wchar_t values[2][TMS_TEXT_LARGE] = {{0}};
    TmsResult result;
    selected_list_text(g_gui.list, 0, values[0], TMS_TEXT_LARGE);
    if (!show_form(owner, L"重置密码", labels, values, 2, 1U << 1)) {
        return;
    }
    result = tms_change_password(&g_gui.app, values[0], values[1]);
    SecureZeroMemory(values[1], sizeof(values[1]));
    if (result != TMS_OK) {
        show_error(owner, result);
    } else {
        MessageBoxW(owner, L"密码已更新。", L"完成", MB_OK | MB_ICONINFORMATION);
    }
}

static void do_forecast(HWND owner, int train)
{
    wchar_t tool_id[TMS_TEXT_SMALL];
    TmsResult result;
    GetWindowTextW(GetDlgItem(g_gui.content, ID_FORECAST_TOOL),
                   tool_id, TMS_TEXT_SMALL);
    if (tool_id[0] == L'\0') {
        show_error(owner, TMS_ERR_INVALID);
        return;
    }
    if (train) {
        SetWindowTextW(g_gui.status, L"正在训练，请稍候...");
        UpdateWindow(g_gui.status);
        result = tms_train_forecast_model(&g_gui.app, tool_id, 1200);
        if (result != TMS_OK) {
            MessageBoxW(owner,
                        L"训练需要至少 30 个周序列样本，且梯度检查必须通过。\n"
                        L"仍可使用移动平均进行预测。",
                        L"模型未训练", MB_OK | MB_ICONINFORMATION);
        }
    }
    result = tms_forecast_demand(&g_gui.app, tool_id, &g_gui.forecast);
    if (result != TMS_OK) {
        show_error(owner, result);
        SetWindowTextW(g_gui.status, g_gui.forecast.message);
        return;
    }
    g_gui.has_forecast = 1;
    SetWindowTextW(g_gui.status, g_gui.forecast.message);
    InvalidateRect(g_gui.chart, NULL, TRUE);
}

static void draw_text(HDC dc, HFONT font, COLORREF color,
                      int x, int y, const wchar_t *text)
{
    HFONT old_font = (HFONT)SelectObject(dc, font);
    SetTextColor(dc, color);
    SetBkMode(dc, TRANSPARENT);
    TextOutW(dc, x, y, text, (int)wcslen(text));
    SelectObject(dc, old_font);
}

static void fill_round_rect(HDC dc, RECT rect, COLORREF color)
{
    HBRUSH brush = CreateSolidBrush(color);
    HPEN pen = CreatePen(PS_SOLID, 1, RGB(229, 233, 240));
    HGDIOBJ old_brush = SelectObject(dc, brush);
    HGDIOBJ old_pen = SelectObject(dc, pen);
    RoundRect(dc, rect.left, rect.top, rect.right, rect.bottom, 14, 14);
    SelectObject(dc, old_pen);
    SelectObject(dc, old_brush);
    DeleteObject(pen);
    DeleteObject(brush);
}

static void draw_dashboard(HDC dc, RECT client)
{
    TmsStats stats = tms_calculate_stats(&g_gui.app);
    const wchar_t *titles[] = {L"库存总价值", L"可用数量", L"借出数量",
                               L"低库存预警", L"逾期记录"};
    wchar_t values[5][64];
    COLORREF colors[] = {COLOR_NAV_ACTIVE, COLOR_GREEN, COLOR_ORANGE,
                         COLOR_RED, COLOR_RED};
    int i;
    int card_width = (client.right - 72) / 5;
    ToolNode *node;
    int max_borrow = 1;
    swprintf(values[0], 64, L"¥ %.2f", stats.total_value);
    swprintf(values[1], 64, L"%d", stats.available_units);
    swprintf(values[2], 64, L"%d", stats.borrowed_units);
    swprintf(values[3], 64, L"%d 种", stats.low_stock_kinds);
    swprintf(values[4], 64, L"%d 条", stats.overdue_records);
    for (i = 0; i < 5; ++i) {
        RECT card = {12 + i * (card_width + 12), 8,
                     12 + i * (card_width + 12) + card_width, 118};
        fill_round_rect(dc, card, COLOR_CARD);
        draw_text(dc, g_gui.font, COLOR_MUTED, card.left + 16, card.top + 18, titles[i]);
        draw_text(dc, g_gui.font_title, colors[i], card.left + 16, card.top + 55, values[i]);
    }
    {
        int split = (client.right * 63) / 100;
        RECT panel = {12, 140, split - 8, client.bottom - 12};
        RECT side = {split + 4, 140, client.right - 12, client.bottom - 12};
        int y = 205;
        fill_round_rect(dc, panel, COLOR_CARD);
        fill_round_rect(dc, side, COLOR_CARD);
        draw_text(dc, g_gui.font_bold, COLOR_TEXT, 32, 162, L"工具借用频次排行");
        for (node = g_gui.app.tools; node != NULL; node = node->next) {
            int count = tms_tool_borrow_count(&g_gui.app, node->value.id);
            if (count > max_borrow) {
                max_borrow = count;
            }
        }
        for (node = g_gui.app.tools; node != NULL && y < client.bottom - 42;
             node = node->next) {
            int count;
            int width;
            RECT bar;
            wchar_t label[160];
            if (node->value.archived) {
                continue;
            }
            count = tms_tool_borrow_count(&g_gui.app, node->value.id);
            width = (int)((split - 350) * (double)count / max_borrow);
            swprintf(label, 160, L"%ls  %ls", node->value.id, node->value.name);
            draw_text(dc, g_gui.font, COLOR_TEXT, 34, y, label);
            bar.left = 250;
            bar.top = y;
            bar.right = 250 + (width < 3 ? 3 : width);
            bar.bottom = y + 21;
            {
                HBRUSH brush = CreateSolidBrush(COLOR_NAV_ACTIVE);
                FillRect(dc, &bar, brush);
                DeleteObject(brush);
            }
            swprintf(label, 160, L"%d", count);
            draw_text(dc, g_gui.font_bold, COLOR_TEXT, bar.right + 10, y, label);
            y += 42;
        }
        draw_text(dc, g_gui.font_bold, COLOR_TEXT, split + 24, 162, L"低库存明细");
        y = 200;
        for (node = g_gui.app.tools; node != NULL && y < 340; node = node->next) {
            wchar_t warning[180];
            if (!node->value.archived &&
                node->value.available < node->value.safety_stock) {
                swprintf(warning, 180, L"%ls  可用 %d / 安全 %d",
                         node->value.name, node->value.available,
                         node->value.safety_stock);
                draw_text(dc, g_gui.font, COLOR_RED, split + 24, y, warning);
                y += 30;
            }
        }
        if (y == 200) {
            draw_text(dc, g_gui.font, COLOR_GREEN, split + 24, y,
                      L"当前没有低库存工具");
        }
        draw_text(dc, g_gui.font_bold, COLOR_TEXT, split + 24, 370, L"库存状态占比");
        {
            RECT pie = {split + 32, 410, split + 210, 588};
            int total = stats.available_units + stats.borrowed_units + stats.damaged_units;
            double available_angle = total ? 360.0 * stats.available_units / total : 360.0;
            double borrowed_angle = total ? 360.0 * stats.borrowed_units / total : 0.0;
            int center_x = (pie.left + pie.right) / 2;
            int center_y = (pie.top + pie.bottom) / 2;
            int radius = (pie.right - pie.left) / 2;
            double start = -90.0;
            double end = start + available_angle;
            HBRUSH brush;
            HBRUSH old;
            POINT start_point;
            POINT end_point;
            start_point.x = center_x + (int)(cos(start * 3.141592653589793 / 180.0) * radius);
            start_point.y = center_y + (int)(sin(start * 3.141592653589793 / 180.0) * radius);
            end_point.x = center_x + (int)(cos(end * 3.141592653589793 / 180.0) * radius);
            end_point.y = center_y + (int)(sin(end * 3.141592653589793 / 180.0) * radius);
            brush = CreateSolidBrush(COLOR_GREEN);
            old = (HBRUSH)SelectObject(dc, brush);
            Pie(dc, pie.left, pie.top, pie.right, pie.bottom,
                start_point.x, start_point.y, end_point.x, end_point.y);
            SelectObject(dc, old);
            DeleteObject(brush);
            start = end;
            end = start + borrowed_angle;
            start_point.x = center_x + (int)(cos(start * 3.141592653589793 / 180.0) * radius);
            start_point.y = center_y + (int)(sin(start * 3.141592653589793 / 180.0) * radius);
            end_point.x = center_x + (int)(cos(end * 3.141592653589793 / 180.0) * radius);
            end_point.y = center_y + (int)(sin(end * 3.141592653589793 / 180.0) * radius);
            brush = CreateSolidBrush(COLOR_ORANGE);
            old = (HBRUSH)SelectObject(dc, brush);
            Pie(dc, pie.left, pie.top, pie.right, pie.bottom,
                start_point.x, start_point.y, end_point.x, end_point.y);
            SelectObject(dc, old);
            DeleteObject(brush);
            if (stats.damaged_units > 0) {
                start = end;
                end = 270.0;
                start_point.x = center_x + (int)(cos(start * 3.141592653589793 / 180.0) * radius);
                start_point.y = center_y + (int)(sin(start * 3.141592653589793 / 180.0) * radius);
                end_point.x = center_x + (int)(cos(end * 3.141592653589793 / 180.0) * radius);
                end_point.y = center_y + (int)(sin(end * 3.141592653589793 / 180.0) * radius);
                brush = CreateSolidBrush(COLOR_RED);
                old = (HBRUSH)SelectObject(dc, brush);
                Pie(dc, pie.left, pie.top, pie.right, pie.bottom,
                    start_point.x, start_point.y, end_point.x, end_point.y);
                SelectObject(dc, old);
                DeleteObject(brush);
            }
            draw_text(dc, g_gui.font, COLOR_GREEN, split + 235, 435, L"■ 可用");
            draw_text(dc, g_gui.font, COLOR_ORANGE, split + 235, 470, L"■ 借出");
            draw_text(dc, g_gui.font, COLOR_RED, split + 235, 505, L"■ 损坏");
        }
    }
}

static void draw_forecast(HDC dc, RECT client)
{
    int i;
    int chart_left = 72;
    int chart_bottom = client.bottom - 72;
    int chart_top = 65;
    int forecast_right = (client.right * 62) / 100;
    int chart_width = forecast_right - chart_left - 20;
    int chart_height = chart_bottom - chart_top;
    double maximum = 1.0;
    HPEN axis_pen;
    if (!g_gui.has_forecast) {
        draw_text(dc, g_gui.font_bold, COLOR_MUTED, 42, 45,
                  L"预测结果将在这里显示");
        return;
    }
    for (i = 0; i < 4; ++i) {
        if (g_gui.forecast.weeks[i] > maximum) {
            maximum = g_gui.forecast.weeks[i];
        }
    }
    draw_text(dc, g_gui.font_bold, COLOR_TEXT, 28, 18, L"未来四周需求预测");
    axis_pen = CreatePen(PS_SOLID, 1, RGB(180, 188, 201));
    SelectObject(dc, axis_pen);
    MoveToEx(dc, chart_left, chart_top, NULL);
    LineTo(dc, chart_left, chart_bottom);
    LineTo(dc, forecast_right - 12, chart_bottom);
    DeleteObject(axis_pen);
    for (i = 0; i < 4; ++i) {
        int slot = chart_width / 4;
        int bar_width = slot / 2;
        int height = (int)(chart_height * g_gui.forecast.weeks[i] / maximum);
        int x = chart_left + i * slot + slot / 4;
        RECT bar = {x, chart_bottom - height, x + bar_width, chart_bottom};
        wchar_t text[80];
        HBRUSH brush = CreateSolidBrush(g_gui.forecast.used_mlp
                                            ? COLOR_NAV_ACTIVE : COLOR_GREEN);
        FillRect(dc, &bar, brush);
        DeleteObject(brush);
        swprintf(text, 80, L"%.1f", g_gui.forecast.weeks[i]);
        draw_text(dc, g_gui.font_bold, COLOR_TEXT, x + 8, chart_bottom - height - 28, text);
        swprintf(text, 80, L"第 %d 周", i + 1);
        draw_text(dc, g_gui.font, COLOR_MUTED, x + 2, chart_bottom + 14, text);
    }
    {
        wchar_t safety[120];
        swprintf(safety, 120, L"建议安全库存：%d 件",
                 g_gui.forecast.suggested_safety_stock);
        draw_text(dc, g_gui.font_title, COLOR_ORANGE, chart_left, client.bottom - 38, safety);
    }
    if (g_gui.app.model.trained && g_gui.app.model.loss_count > 1 &&
        _wcsicmp(g_gui.app.model.tool_id, g_gui.forecast.tool_id) == 0) {
        int left = forecast_right + 25;
        int right = client.right - 28;
        int top = 85;
        int bottom = chart_bottom;
        double max_loss = g_gui.app.model.losses[0];
        double min_loss = g_gui.app.model.losses[0];
        HPEN loss_pen = CreatePen(PS_SOLID, 2, COLOR_NAV_ACTIVE);
        HPEN old_pen;
        draw_text(dc, g_gui.font_bold, COLOR_TEXT, left, 35, L"验证集损失曲线");
        for (i = 1; i < g_gui.app.model.loss_count; ++i) {
            max_loss = fmax(max_loss, g_gui.app.model.losses[i]);
            min_loss = fmin(min_loss, g_gui.app.model.losses[i]);
        }
        if (max_loss - min_loss < 1e-10) {
            max_loss = min_loss + 1.0;
        }
        old_pen = (HPEN)SelectObject(dc, loss_pen);
        for (i = 0; i < g_gui.app.model.loss_count; ++i) {
            int x = left + (right - left) * i / (g_gui.app.model.loss_count - 1);
            int y = bottom - (int)((bottom - top) *
                    (g_gui.app.model.losses[i] - min_loss) / (max_loss - min_loss));
            if (i == 0) {
                MoveToEx(dc, x, y, NULL);
            } else {
                LineTo(dc, x, y);
            }
        }
        SelectObject(dc, old_pen);
        DeleteObject(loss_pen);
    }
}

static LRESULT CALLBACK chart_proc(HWND window, UINT message,
                                   WPARAM w_param, LPARAM l_param)
{
    (void)w_param;
    (void)l_param;
    if (message == WM_PAINT) {
        PAINTSTRUCT paint;
        RECT client;
        HDC dc = BeginPaint(window, &paint);
        HDC memory = CreateCompatibleDC(dc);
        HBITMAP bitmap;
        HBITMAP old_bitmap;
        GetClientRect(window, &client);
        bitmap = CreateCompatibleBitmap(dc, client.right, client.bottom);
        old_bitmap = (HBITMAP)SelectObject(memory, bitmap);
        FillRect(memory, &client, g_gui.background_brush);
        if (g_gui.page == PAGE_DASHBOARD) {
            draw_dashboard(memory, client);
        } else {
            draw_forecast(memory, client);
        }
        BitBlt(dc, 0, 0, client.right, client.bottom, memory, 0, 0, SRCCOPY);
        SelectObject(memory, old_bitmap);
        DeleteObject(bitmap);
        DeleteDC(memory);
        EndPaint(window, &paint);
        return 0;
    }
    return DefWindowProcW(window, message, w_param, l_param);
}

static LRESULT CALLBACK content_proc(HWND window, UINT message,
                                     WPARAM w_param, LPARAM l_param)
{
    if (message == WM_COMMAND || message == WM_NOTIFY) {
        return SendMessageW(GetParent(window), message, w_param, l_param);
    }
    if (message == WM_CTLCOLORSTATIC) {
        SetBkMode((HDC)w_param, TRANSPARENT);
        SetTextColor((HDC)w_param, COLOR_TEXT);
        return (LRESULT)g_gui.background_brush;
    }
    if (message == WM_ERASEBKGND) {
        RECT client;
        GetClientRect(window, &client);
        FillRect((HDC)w_param, &client, g_gui.background_brush);
        return 1;
    }
    return DefWindowProcW(window, message, w_param, l_param);
}

static void apply_role_permissions(void)
{
    int admin = g_gui.app.current_role == ROLE_ADMIN;
    HWND control;
    if (g_gui.page == PAGE_TOOLS) {
        EnableWindow(GetDlgItem(g_gui.content, ID_TOOL_ADD), admin);
        EnableWindow(GetDlgItem(g_gui.content, ID_TOOL_EDIT), admin);
        EnableWindow(GetDlgItem(g_gui.content, ID_TOOL_DELETE), admin);
    }
    control = GetDlgItem(g_gui.main_window, ID_NAV_USERS);
    if (control != NULL) {
        EnableWindow(control, admin);
    }
}

static void resize_page(int width, int height)
{
    int content_width = width - 190;
    int content_height = height - 64;
    if (g_gui.content == NULL) {
        return;
    }
    MoveWindow(g_gui.content, 190, 64, content_width, content_height, TRUE);
    if (g_gui.page == PAGE_DASHBOARD && g_gui.chart != NULL) {
        MoveWindow(g_gui.chart, 24, 100, content_width - 48,
                   content_height - 120, TRUE);
    } else if ((g_gui.page == PAGE_TOOLS || g_gui.page == PAGE_RECORDS) &&
               g_gui.list != NULL) {
        MoveWindow(g_gui.list, 28, 162, content_width - 56,
                   content_height - 185, TRUE);
    } else if (g_gui.page == PAGE_FORECAST && g_gui.chart != NULL) {
        MoveWindow(g_gui.chart, 28, 195, content_width - 56,
                   content_height - 215, TRUE);
    }
}

static void handle_export(HWND owner, int kind)
{
    wchar_t path[TMS_PATH_CAP];
    TmsResult result;
    if (kind == 0) {
        get_export_path(L"工具信息", path, TMS_PATH_CAP);
        result = tms_export_tools_csv(&g_gui.app, path);
    } else if (kind == 1) {
        get_export_path(L"借还记录", path, TMS_PATH_CAP);
        result = tms_export_records_csv(&g_gui.app, path);
    } else {
        get_export_path(L"统计结果", path, TMS_PATH_CAP);
        result = tms_export_stats_csv(&g_gui.app, path);
    }
    if (result != TMS_OK) {
        show_error(owner, result);
    } else {
        wchar_t message[TMS_PATH_CAP + 64];
        swprintf(message, TMS_PATH_CAP + 64, L"已导出到：\n%ls", path);
        MessageBoxW(owner, message, L"导出完成", MB_OK | MB_ICONINFORMATION);
    }
}

static void handle_command(HWND window, int id)
{
    switch (id) {
    case ID_NAV_DASHBOARD:
        show_page(PAGE_DASHBOARD);
        break;
    case ID_NAV_TOOLS:
        show_page(PAGE_TOOLS);
        apply_role_permissions();
        break;
    case ID_NAV_RECORDS:
        show_page(PAGE_RECORDS);
        break;
    case ID_NAV_FORECAST:
        show_page(PAGE_FORECAST);
        break;
    case ID_NAV_USERS:
        if (g_gui.app.current_role == ROLE_ADMIN) {
            show_page(PAGE_USERS);
        }
        break;
    case ID_NAV_LOGOUT:
        if (MessageBoxW(window, L"保存数据并退出系统？", L"安全退出",
                        MB_YESNO | MB_ICONQUESTION) == IDYES) {
            tms_save(&g_gui.app);
            tms_logout(&g_gui.app);
            DestroyWindow(window);
        }
        break;
    case ID_DASH_EXPORT:
        handle_export(window, 2);
        break;
    case ID_TOOL_SEARCH:
        GetWindowTextW(GetDlgItem(g_gui.content, ID_TOOL_ID_FILTER),
                       g_gui.tool_filter.id, TMS_TEXT_SMALL);
        GetWindowTextW(GetDlgItem(g_gui.content, ID_TOOL_NAME_FILTER),
                       g_gui.tool_filter.name, TMS_TEXT_MEDIUM);
        GetWindowTextW(GetDlgItem(g_gui.content, ID_TOOL_TYPE_FILTER),
                       g_gui.tool_filter.type, TMS_TEXT_MEDIUM);
        refresh_tools();
        break;
    case ID_TOOL_RESET:
        memset(&g_gui.tool_filter, 0, sizeof(g_gui.tool_filter));
        show_page(PAGE_TOOLS);
        apply_role_permissions();
        break;
    case ID_TOOL_ADD:
        do_add_tool(window);
        break;
    case ID_TOOL_EDIT:
        do_edit_tool(window);
        break;
    case ID_TOOL_DELETE:
        do_delete_tool(window);
        break;
    case ID_TOOL_EXPORT:
        handle_export(window, 0);
        break;
    case ID_RECORD_SEARCH:
        GetWindowTextW(GetDlgItem(g_gui.content, ID_RECORD_TOOL_FILTER),
                       g_gui.record_filter.tool_id, TMS_TEXT_SMALL);
        GetWindowTextW(GetDlgItem(g_gui.content, ID_RECORD_BORROWER_FILTER),
                       g_gui.record_filter.borrower, TMS_TEXT_MEDIUM);
        g_gui.record_filter.state =
            ComboBox_GetCurSel(GetDlgItem(g_gui.content, ID_RECORD_STATE_FILTER)) - 1;
        refresh_records();
        break;
    case ID_RECORD_RESET:
        memset(&g_gui.record_filter, 0, sizeof(g_gui.record_filter));
        g_gui.record_filter.state = -1;
        show_page(PAGE_RECORDS);
        break;
    case ID_RECORD_BORROW:
        do_borrow(window);
        break;
    case ID_RECORD_RETURN:
        do_return(window);
        break;
    case ID_RECORD_EXPORT:
        handle_export(window, 1);
        break;
    case ID_FORECAST_RUN:
        do_forecast(window, 0);
        break;
    case ID_FORECAST_TRAIN:
        do_forecast(window, 1);
        break;
    case ID_USER_ADD:
        do_add_user(window);
        break;
    case ID_USER_TOGGLE:
        do_toggle_user(window);
        break;
    case ID_USER_PASSWORD:
        do_password(window);
        break;
    default:
        break;
    }
}

static LRESULT CALLBACK main_proc(HWND window, UINT message,
                                  WPARAM w_param, LPARAM l_param)
{
    switch (message) {
    case WM_CREATE:
    {
        wchar_t user_text[128];
        g_gui.main_window = window;
        make_control(0, L"STATIC", L"FT",
                     WS_CHILD | WS_VISIBLE | SS_CENTER,
                     20, 14, 44, 36, window, 0, g_gui.font_title);
        make_label(window, L"工厂工具管理", 70, 17, 220, 32, g_gui.font_bold);
        swprintf(user_text, 128, L"%ls  |  %ls",
                 g_gui.app.current_user, tms_role_text(g_gui.app.current_role));
        make_label(window, user_text, 970, 20, 280, 28, g_gui.font);
        make_button(window, L"运营仪表盘", ID_NAV_DASHBOARD, 18, 94, 154, 42);
        make_button(window, L"工具信息管理", ID_NAV_TOOLS, 18, 146, 154, 42);
        make_button(window, L"工具借还管理", ID_NAV_RECORDS, 18, 198, 154, 42);
        make_button(window, L"智能需求预测", ID_NAV_FORECAST, 18, 250, 154, 42);
        make_button(window, L"用户与权限", ID_NAV_USERS, 18, 302, 154, 42);
        make_button(window, L"安全退出", ID_NAV_LOGOUT, 18, 700, 154, 42);
        g_gui.content = make_control(0, CONTENT_CLASS, L"",
                                     WS_CHILD | WS_VISIBLE,
                                     190, 64, 1080, 700, window, 0, NULL);
        show_page(PAGE_DASHBOARD);
        apply_role_permissions();
        return 0;
    }
    case WM_COMMAND:
        if (HIWORD(w_param) == BN_CLICKED || HIWORD(w_param) == 0) {
            handle_command(window, LOWORD(w_param));
        }
        return 0;
    case WM_NOTIFY:
        if (((NMHDR *)l_param)->code == NM_DBLCLK) {
            if (g_gui.page == PAGE_TOOLS && g_gui.app.current_role == ROLE_ADMIN) {
                do_edit_tool(window);
            } else if (g_gui.page == PAGE_RECORDS) {
                do_return(window);
            }
        }
        return 0;
    case WM_SIZE:
        resize_page(LOWORD(l_param), HIWORD(l_param));
        MoveWindow(GetDlgItem(window, ID_NAV_LOGOUT), 18,
                   HIWORD(l_param) - 62, 154, 42, TRUE);
        return 0;
    case WM_GETMINMAXINFO:
        ((MINMAXINFO *)l_param)->ptMinTrackSize.x = 1120;
        ((MINMAXINFO *)l_param)->ptMinTrackSize.y = 720;
        return 0;
    case WM_CTLCOLORSTATIC:
        SetBkMode((HDC)w_param, TRANSPARENT);
        SetTextColor((HDC)w_param, COLOR_TEXT);
        return (LRESULT)g_gui.background_brush;
    case WM_ERASEBKGND:
    {
        RECT client;
        HBRUSH nav = CreateSolidBrush(COLOR_NAV);
        GetClientRect(window, &client);
        FillRect((HDC)w_param, &client, g_gui.background_brush);
        client.right = 190;
        client.top = 64;
        FillRect((HDC)w_param, &client, nav);
        DeleteObject(nav);
        return 1;
    }
    case WM_CLOSE:
        if (MessageBoxW(window, L"保存数据并退出系统？", L"确认退出",
                        MB_YESNO | MB_ICONQUESTION) == IDYES) {
            tms_save(&g_gui.app);
            DestroyWindow(window);
        }
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    default:
        break;
    }
    return DefWindowProcW(window, message, w_param, l_param);
}

static int register_classes(HINSTANCE instance)
{
    WNDCLASSEXW window_class;
    memset(&window_class, 0, sizeof(window_class));
    window_class.cbSize = sizeof(window_class);
    window_class.hInstance = instance;
    window_class.hCursor = LoadCursorW(NULL, IDC_ARROW);
    window_class.hIcon = LoadIconW(NULL, IDI_APPLICATION);
    window_class.hbrBackground = g_gui.background_brush;

    window_class.lpfnWndProc = main_proc;
    window_class.lpszClassName = APP_CLASS;
    if (!RegisterClassExW(&window_class)) {
        return 0;
    }
    window_class.lpfnWndProc = login_proc;
    window_class.lpszClassName = LOGIN_CLASS;
    if (!RegisterClassExW(&window_class)) {
        return 0;
    }
    window_class.lpfnWndProc = form_proc;
    window_class.lpszClassName = FORM_CLASS;
    if (!RegisterClassExW(&window_class)) {
        return 0;
    }
    window_class.lpfnWndProc = chart_proc;
    window_class.lpszClassName = CHART_CLASS;
    if (!RegisterClassExW(&window_class)) {
        return 0;
    }
    window_class.lpfnWndProc = content_proc;
    window_class.lpszClassName = CONTENT_CLASS;
    if (!RegisterClassExW(&window_class)) {
        return 0;
    }
    return 1;
}

int tms_run_gui(HINSTANCE instance, int show_command)
{
    MSG message;
    int used_backup = 0;
    TmsResult result;
    memset(&g_gui, 0, sizeof(g_gui));
    g_gui.instance = instance;
    g_gui.record_filter.state = -1;
    g_gui.background_brush = CreateSolidBrush(COLOR_BG);
    g_gui.font = CreateFontW(-17, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                             DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                             CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                             DEFAULT_PITCH, L"Microsoft YaHei UI");
    g_gui.font_bold = CreateFontW(-18, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                                  DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                                  CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                                  DEFAULT_PITCH, L"Microsoft YaHei UI");
    g_gui.font_title = CreateFontW(-26, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                                   DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                                   CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                                   DEFAULT_PITCH, L"Microsoft YaHei UI");
    if (!register_classes(instance)) {
        MessageBoxW(NULL, L"窗口组件初始化失败。", L"启动失败", MB_OK | MB_ICONERROR);
        return 1;
    }
    tms_init(&g_gui.app);
    result = tms_set_base_dir_from_executable(&g_gui.app);
    if (result == TMS_OK) {
        result = tms_load(&g_gui.app, &used_backup);
    }
    if (result != TMS_OK) {
        MessageBoxW(NULL, tms_result_message(result), L"数据加载失败",
                    MB_OK | MB_ICONERROR);
        tms_free(&g_gui.app);
        return 1;
    }
    if (used_backup) {
        MessageBoxW(NULL, L"主数据文件损坏，系统已从备份恢复。",
                    L"数据恢复", MB_OK | MB_ICONWARNING);
    }
    if (!show_login(&g_gui.app)) {
        tms_free(&g_gui.app);
        return 0;
    }
    if (g_gui.app.tools == NULL &&
        MessageBoxW(NULL,
                    L"检测到首次运行。\n是否生成明确标注的演示工具和历史借还数据？\n"
                    L"选择“否”将进入空白系统。",
                    L"初始化系统", MB_YESNO | MB_ICONQUESTION) == IDYES) {
        result = tms_seed_demo_data(&g_gui.app);
        if (result != TMS_OK) {
            show_error(NULL, result);
        }
    }
    g_gui.main_window = CreateWindowExW(0, APP_CLASS,
                                         L"工厂工具管理信息系统",
                                         WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
                                         CW_USEDEFAULT, CW_USEDEFAULT,
                                         1280, 800, NULL, NULL, instance, NULL);
    if (g_gui.main_window == NULL) {
        tms_free(&g_gui.app);
        return 1;
    }
    center_window(g_gui.main_window, NULL);
    ShowWindow(g_gui.main_window, show_command);
    UpdateWindow(g_gui.main_window);
    while (GetMessageW(&message, NULL, 0, 0) > 0) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    tms_save(&g_gui.app);
    tms_free(&g_gui.app);
    DeleteObject(g_gui.font);
    DeleteObject(g_gui.font_bold);
    DeleteObject(g_gui.font_title);
    DeleteObject(g_gui.background_brush);
    return (int)message.wParam;
}
