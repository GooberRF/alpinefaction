#include <windows.h>
#include <commctrl.h>
#include "dialog_tooltips.h"

// A popup is owned by the top-level window, so a child dialog's tooltip would outlive it: it goes with the dialog.
static LRESULT CALLBACK tooltip_dialog_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR subclass_id,
                                            DWORD_PTR tooltip)
{
    if (msg == WM_NCDESTROY) {
        RemoveWindowSubclass(hwnd, tooltip_dialog_proc, subclass_id);
        DestroyWindow(reinterpret_cast<HWND>(tooltip));
    }
    return DefSubclassProc(hwnd, msg, wp, lp);
}

// A tooltip destroyed first (by its caller, or with its owner) lets go of its dialog.
static LRESULT CALLBACK tooltip_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR subclass_id, DWORD_PTR hdlg)
{
    if (msg == WM_NCDESTROY) {
        RemoveWindowSubclass(reinterpret_cast<HWND>(hdlg), tooltip_dialog_proc, reinterpret_cast<UINT_PTR>(hwnd));
        RemoveWindowSubclass(hwnd, tooltip_proc, subclass_id);
    }
    return DefSubclassProc(hwnd, msg, wp, lp);
}

HWND alpine_dlg_add_tooltips(HWND hdlg, std::span<const DialogTooltip> tips)
{
    HWND tooltip =
        CreateWindowExA(WS_EX_TOPMOST, TOOLTIPS_CLASSA, nullptr, WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX, CW_USEDEFAULT,
                        CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, hdlg, nullptr, nullptr, nullptr);
    if (!tooltip) return nullptr;
    SetWindowSubclass(hdlg, tooltip_dialog_proc, reinterpret_cast<UINT_PTR>(tooltip),
                      reinterpret_cast<DWORD_PTR>(tooltip));
    SetWindowSubclass(tooltip, tooltip_proc, 1, reinterpret_cast<DWORD_PTR>(hdlg));

    RECT wrap{0, 0, 180, 0};
    MapDialogRect(hdlg, &wrap);
    SendMessageA(tooltip, TTM_SETMAXTIPWIDTH, 0, wrap.right);

    for (const DialogTooltip& tip : tips) {
        HWND control = GetDlgItem(hdlg, tip.control_id);
        if (!control || !tip.text) continue;

        // The V2 size is the one both comctl32 5.8 and 6 accept.
        TOOLINFOA ti{};
        ti.cbSize = TTTOOLINFOA_V2_SIZE;
        ti.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
        ti.hwnd = hdlg;
        ti.uId = reinterpret_cast<UINT_PTR>(control);
        ti.lpszText = const_cast<char*>(tip.text);
        SendMessageA(tooltip, TTM_ADDTOOLA, 0, reinterpret_cast<LPARAM>(&ti));

        // A disabled control, or a static without SS_NOTIFY, leaves the mouse to the dialog.
        ti.uFlags = TTF_SUBCLASS;
        ti.uId = static_cast<UINT_PTR>(tip.control_id);
        GetWindowRect(control, &ti.rect);
        MapWindowPoints(nullptr, hdlg, reinterpret_cast<POINT*>(&ti.rect), 2);
        SendMessageA(tooltip, TTM_ADDTOOLA, 0, reinterpret_cast<LPARAM>(&ti));
    }
    return tooltip;
}

void alpine_dlg_update_tooltip(HWND hdlg, int control_id, const char* text)
{
    const HWND control = GetDlgItem(hdlg, control_id);
    if (!control) return;
    // The tooltip is a top-level window owned by the dialog's top-level window (a child dialog can't own it).
    const HWND owner = GetAncestor(hdlg, GA_ROOT);
    for (HWND tooltip = FindWindowExA(nullptr, nullptr, TOOLTIPS_CLASSA, nullptr); tooltip;
         tooltip = FindWindowExA(nullptr, tooltip, TOOLTIPS_CLASSA, nullptr)) {
        if (GetWindow(tooltip, GW_OWNER) != owner) continue;
        // Both tools alpine_dlg_add_tooltips added for the control
        for (UINT_PTR id : {reinterpret_cast<UINT_PTR>(control), static_cast<UINT_PTR>(control_id)}) {
            TOOLINFOA ti{};
            ti.cbSize = TTTOOLINFOA_V2_SIZE;
            ti.hwnd = hdlg;
            ti.uId = id;
            ti.lpszText = const_cast<char*>(text);
            SendMessageA(tooltip, TTM_UPDATETIPTEXTA, 0, reinterpret_cast<LPARAM>(&ti));
        }
    }
}
