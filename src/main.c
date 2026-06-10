#include "tms.h"

#include <commctrl.h>

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE previous_instance,
                    PWSTR command_line, int show_command)
{
    INITCOMMONCONTROLSEX controls;
    (void)previous_instance;
    (void)command_line;
    controls.dwSize = sizeof(controls);
    controls.dwICC = ICC_LISTVIEW_CLASSES | ICC_STANDARD_CLASSES |
                     ICC_TAB_CLASSES | ICC_PROGRESS_CLASS;
    InitCommonControlsEx(&controls);
    return tms_run_gui(instance, show_command);
}
