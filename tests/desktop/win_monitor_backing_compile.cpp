#include "apps/desktop/win_monitor_lab_panel.hpp"

#ifndef VOXGLEAM_WINDOWS_PAGE_HAS_BACKING
#error The compile-only backing pane fixture must enable the Windows lab branch
#endif

// Deliberately not linked into VoxGleam or any fixture executable. Compiling
// the opt-in implementation must not start a page, thread or audio endpoint.
void vgCompileWindowsBackingPane() {
    desktop::WinMonitorLabPanel pane(nullptr);
    pane.setBounds(0,0,780,440);
}
