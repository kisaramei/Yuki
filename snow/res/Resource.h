// resource.h
#pragma once

#define IDS_APP_TITLE          103
#define IDR_MAINFRAME          128
#define IDI_SNOW               107
#define IDI_SMALL              108
#define IDC_SNOW               109
#define IDC_MYICON             2

#define IDD_ABOUTBOX           103

// --- 内嵌高精度 PNG 美术资源 (RCDATA) ---
#define IDR_PNG_HAIRPIN        3101
#define IDR_PNG_YUKI_PEEK      3102

// --- 托盘菜单命令 ---
#define IDM_EXIT               105
#define IDM_ABOUT              104
#define IDM_TRAY_SETTING       1003
#define IDM_TRAY_PAUSE         1010
#define IDM_TRAY_PALETTE_Y2K      1011
#define IDM_TRAY_PALETTE_ICE      1012
#define IDM_TRAY_PALETTE_WARM     1013
#define IDM_TRAY_TOGGLE_ACCUM     1014
#define IDM_TRAY_TOGGLE_MELT      1015
#define IDM_TRAY_TOGGLE_MOUSE     1016
#define IDM_TRAY_CLEAR_SNOW       1017
#define IDM_TRAY_PALETTE_TWILIGHT 1018
#define IDM_TRAY_TOGGLE_FSPAUSE   1019
#define IDM_TRAY_TOGGLE_AUTOSTART 1020
#define IDM_TRAY_CHECK_UPDATE     1021

// --- 经典回退设置对话框 ID (保留兼容) ---
#define IDD_SETTINGS           2000
#define IDC_SLIDER_COUNT       2001
#define IDC_SLIDER_SPEED       2002
#define IDC_SLIDER_WIND        2003
#define IDC_LABEL_COUNT        2004
#define IDC_LABEL_SPEED        2005
#define IDC_LABEL_WIND         2006
#define IDC_BTN_RESET          2007
#define IDC_SLIDER_HEIGHT      2008
#define IDC_LABEL_HEIGHT       2009
#define IDC_COMBO_PALETTE      2010
#define IDC_CHECK_ACCUM        2011
#define IDC_CHECK_MELT         2012
#define IDC_BTN_CLEAR_SNOW     2013
#define IDC_SLIDER_CRYSTALS    2014
#define IDC_LABEL_CRYSTALS     2015
#define IDC_CHECK_MOUSE        1005

#ifndef IDC_STATIC
#define IDC_STATIC -1
#endif
