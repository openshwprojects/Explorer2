#pragma once

namespace Explorer2 {

enum CommandId : int {
    CMD_NONE = 0,

    // Ribbon Tabs & Chrome
    CMD_TAB_FILE = 1,
    CMD_TAB_HOME = 2,
    CMD_TAB_SHARE = 3,
    CMD_TAB_VIEW = 4,
    CMD_TOGGLE_LANG = 5,
    CMD_TOGGLE_RIBBON = 6,
    CMD_TAB_SEARCH = 7,
    CMD_TAB_HARDWARE = 8,

    // Home Tab Commands
    CMD_PIN_QUICK = 10,
    CMD_COPY = 11,
    CMD_PASTE = 12,
    CMD_CUT = 13,
    CMD_COPY_PATH = 14,
    CMD_PASTE_SHORTCUT = 15,
    CMD_MOVE_TO = 16,
    CMD_COPY_TO = 17,
    CMD_DELETE_MAIN = 18,      // "Kosz" big button (move to Recycle Bin)
    CMD_DELETE_DROPDOWN = 19,  // Bottom "Usuń v" arrow (Menu: Recycle / Permanent / Confirm)
    CMD_RENAME = 20,
    CMD_NEW_FOLDER = 21,
    CMD_NEW_ITEM = 22,
    CMD_PROPERTIES = 23,
    CMD_OPEN = 24,
    CMD_EDIT = 25,
    CMD_SELECT_ALL = 26,
    CMD_SELECT_NONE = 27,
    CMD_INVERT_SEL = 28,
    CMD_DELETE_PERM = 29,      // Top half of split "Usuń" button (permanent delete)

    // View Tab & Status Bar Mode Switchers
    CMD_TOGGLE_NAVPANE = 40,
    CMD_TOGGLE_PREVIEWPANE = 41,
    CMD_VIEW_EXTRALARGE = 42,
    CMD_VIEW_LARGE = 43,
    CMD_VIEW_MEDIUM = 44,
    CMD_VIEW_SMALL = 45,
    CMD_VIEW_LIST = 46,
    CMD_VIEW_DETAILS = 47,
    CMD_VIEW_FULLVIEWER = 48,
    CMD_VIEW_FULLSCREEN = 49,
    CMD_TOGGLE_EXT = 50,
    CMD_TOGGLE_HIDDEN = 51,
    CMD_VIEW_JUMBO = 52,
    CMD_VIEW_PROPORTIONS = 53,
    CMD_VIEW_PIECHART = 54,

    // Navigation Bar & Column Header Buttons
    CMD_NAV_BACK = 60,
    CMD_NAV_FORWARD = 61,
    CMD_NAV_UP = 62,
    CMD_NAV_REFRESH = 63,
    CMD_CLEAR_SEARCH = 64,
    CMD_CALC_FOLDER_SIZES = 65,
    CMD_SEARCH_ADVANCED_GEAR = 66,
    CMD_SEARCH_TRIGGER_BTN = 67,

    // Full Viewer Canvas HUD Buttons
    CMD_VIEWER_PREV = 70,
    CMD_VIEWER_NEXT = 71,
    CMD_VIEWER_DELETE = 72,
    CMD_VIEWER_PERM_DELETE = 73,
    CMD_VIEWER_ZOOM_FIT = 74,
    CMD_VIEWER_ZOOM_100 = 75,
    CMD_VIEWER_FULLSCREEN = 76,
    CMD_VIEWER_CLOSE = 77,
    CMD_MEDIA_PLAY_PAUSE = 78,
    CMD_MEDIA_SEEK_BAR = 79,

    // Advanced Search ("Wyszukiwanie") Ribbon Tab Commands (80..125)
    CMD_SEARCH_START = 80,
    CMD_SEARCH_STOP = 81,
    CMD_SEARCH_RESET_FILTERS = 82,
    CMD_SEARCH_CHK_RECURSIVE = 83,
    CMD_SEARCH_CHK_FILES = 84,
    CMD_SEARCH_CHK_FOLDERS = 85,
    CMD_SEARCH_CHK_CASESENS = 86,
    CMD_SEARCH_CHK_CONTENT = 87,
    CMD_SEARCH_CHK_REGEX = 88,

    CMD_SEARCH_CHK_DATE = 90,
    CMD_SEARCH_EDIT_DATE_FROM = 91,
    CMD_SEARCH_EDIT_DATE_TO = 92,
    CMD_SEARCH_PRESET_TODAY = 93,
    CMD_SEARCH_PRESET_7DAYS = 94,
    CMD_SEARCH_PRESET_30DAYS = 95,
    CMD_SEARCH_PRESET_YEAR = 96,

    CMD_SEARCH_CHK_SIZE = 100,
    CMD_SEARCH_EDIT_SIZE_MIN = 101,
    CMD_SEARCH_EDIT_SIZE_MAX = 102,
    CMD_SEARCH_CYCLE_SIZE_UNIT = 103,
    CMD_SEARCH_PRESET_SMALL = 104,
    CMD_SEARCH_PRESET_GT10MB = 105,
    CMD_SEARCH_PRESET_GT100MB = 106,
    CMD_SEARCH_PRESET_GT1GB = 107,

    CMD_SEARCH_CHK_TYPE = 110,
    CMD_SEARCH_CAT_IMAGES = 111,
    CMD_SEARCH_CAT_MEDIA = 112,
    CMD_SEARCH_CAT_CODE = 113,
    CMD_SEARCH_CAT_ARCHIVES = 114,
    CMD_SEARCH_CAT_MODELS = 115,
    CMD_SEARCH_CAT_APPS = 116,
    CMD_SEARCH_CAT_DOCS = 117,
    CMD_SEARCH_TYPE_LIST_MENU = 118,
    CMD_SEARCH_EDIT_CUSTOM_EXT = 119,

    // Share ("Udostępnianie") & File ("Plik") Ribbon Tab Commands (120..135)
    CMD_SHARE_ZIP = 120,
    CMD_SHARE_EXTRACT_ZIP = 121,
    CMD_SHARE_EMAIL = 122,
    CMD_SHARE_PRINT = 123,
    CMD_SHARE_COPY_NAME = 124,
    CMD_SHARE_WIN_EXPLORER = 125,
    CMD_SHARE_POWERSHELL = 126,
    CMD_SHARE_CMD = 127,
    CMD_SHARE_MAP_DRIVE = 128,
    CMD_SHARE_DISCONNECT_DRIVE = 129,
    CMD_FILE_NEW_WINDOW = 130,
    CMD_FILE_EXIT = 131,

    // Hardware Pro Mode ("Sprzęt") Ribbon & Dashboard Commands (140..165)
    CMD_HW_SUB_ALL = 140,
    CMD_HW_SUB_CPU = 141,
    CMD_HW_SUB_GPU = 142,
    CMD_HW_SUB_RAM = 143,
    CMD_HW_SUB_MOBO = 144,
    CMD_HW_SUB_DISKS = 145,
    CMD_HW_SUB_NET = 146,
    CMD_HW_SUB_SYSTEM = 147,
    CMD_HW_REFRESH = 148,
    CMD_HW_TOGGLE_LIVE = 149,
    CMD_HW_BENCH_CPU = 150,
    CMD_HW_BENCH_RAM = 151,
    CMD_HW_COPY_REPORT = 152,
    CMD_HW_SAVE_REPORT = 153,
    CMD_HW_OPEN_DEVMGR = 154,
    CMD_HW_OPEN_TASKMGR = 155,
    CMD_HW_OPEN_MSINFO = 156,
    CMD_HW_OPEN_DXDIAG = 157,
    CMD_HW_BACK_TO_FILES = 158,
    CMD_HW_SUB_THERMAL = 159,
    CMD_HW_RELAUNCH_ADMIN = 160,
    CMD_HW_REFRESH_SMART = 161,
    CMD_HW_NET_SETTINGS = 162,   // card-hit only: opens the Windows adapter properties dialog
    CMD_HW_SELECT_DISK = 163,    // card-hit only: selects a physical disk for the SMART panel

    // "Programy" (installed programs) tab: add / remove programs
    CMD_TAB_PROGRAMS = 164,
    CMD_PROG_ADD = 165,            // pick an installer (.exe / .msi / .msix) and run it
    CMD_PROG_UNINSTALL = 166,      // uninstall the selected program
    CMD_PROG_REFRESH = 167,
    CMD_PROG_APPWIZ = 168,         // classic "Programs and Features"
    CMD_PROG_SETTINGS = 169,       // Windows Settings > Apps & features
    CMD_PROG_OPENLOC = 170,        // open install folder of the selected program
    CMD_PROG_SELECT = 171,         // card-hit only: row click (actionArg = registry key)
    CMD_PROG_UNINSTALL_ROW = 172,  // card-hit only: per-row uninstall button
    CMD_PROG_SORT = 173,           // card-hit only: column header (actionIndex = column)

    // "Monitoring" tab: background recorder + history graphs
    CMD_TAB_MONITORING = 174,
    CMD_MON_TOGGLE = 175,          // start / stop the background recorder
    CMD_MON_AUTOSTART = 176,       // start the recorder at Windows logon
    CMD_MON_RANGE = 177,           // card-hit only: time range chip (actionIndex = range)
    CMD_MON_INTERVAL = 178,        // cycle sampling interval
    CMD_MON_RETENTION = 179,       // cycle retention (days)
    CMD_MON_OPENDIR = 180,         // open the data folder in Explorer
    CMD_MON_REFRESH = 181,         // reload history now
    CMD_MON_ELEVATED = 182,        // run the recorder as administrator (SATA SMART)
    CMD_MON_ZOOM = 183,            // card-hit only: chart "fill window" (actionIndex = chart id, -1 = back)

    // "LAN" tab: network scanner + SSDP
    CMD_TAB_LAN = 184,
    CMD_LAN_SCAN = 185,            // start / stop host discovery
    CMD_LAN_SSDP = 186,            // SSDP (UPnP) discovery
    CMD_LAN_ADAPTER = 187,         // next adapter (rescans)
    CMD_LAN_SELECT = 188,          // card-hit only: select a host (actionArg = ip)
    CMD_LAN_PORTSCAN = 189,        // TCP port scan of the selected host
    CMD_LAN_OPEN_WEB = 190,        // open actionArg (URL) in the default browser
    CMD_LAN_OPEN_SMB = 191,        // open \\<actionArg ip> in Windows Explorer
    CMD_LAN_COPY = 192,            // copy actionArg to the clipboard

    // Git dock
    CMD_TOGGLE_GIT = 193,          // "Integracja Git / SVN" checkbox
    CMD_TAB_LOG = 194,             // "Log" tab
    CMD_LOG_LEVEL = 195,           // cycle the minimum level filter (all / warnings+ / errors)
    CMD_LOG_CLEAR = 196,           // clear the on-screen list (the file is kept)
    CMD_LOG_OPEN_FOLDER = 197,     // open the Logs folder
    CMD_LOG_OPEN_FILE = 198,       // open this run's log file in the default editor
    CMD_LOG_COPY = 199,            // copy actionArg (a log line) / the whole visible log if empty

    CMD_BASE_SEARCH_EXT_MENU = 700, // 700..799

    // Context Menu / Dropdown IDs
    CMD_CTX_OPEN = 200,
    CMD_CTX_OPEN_NEW_WINDOW = 201,
    CMD_CTX_PIN_QUICK = 202,
    CMD_CTX_FULLVIEWER = 203,
    CMD_CTX_FULLSCREEN = 204,
    CMD_CTX_EDIT_IMAGE = 205,
    CMD_CTX_SET_WALLPAPER = 206,
    CMD_CTX_ROTATE_CW = 207,
    CMD_CTX_ROTATE_CCW = 208,
    CMD_CTX_EXPLORER = 209,
    CMD_CTX_TERMINAL = 210,
    CMD_CTX_CUT = 211,
    CMD_CTX_COPY = 212,
    CMD_CTX_PASTE = 213,
    CMD_CTX_PASTE_SHORTCUT = 214,
    CMD_CTX_COPY_PATH = 215,
    CMD_CTX_CREATE_SHORTCUT = 216,
    CMD_CTX_DELETE_RECYCLE = 217,
    CMD_CTX_DELETE_PERM = 218,
    CMD_CTX_TOGGLE_CONFIRM = 219,
    CMD_CTX_RENAME = 220,
    CMD_CTX_PROPERTIES = 221,
    CMD_CTX_REFRESH = 222,
    CMD_CTX_UNDO_DELETE = 223,
    CMD_CTX_NATIVE_SHELL_MENU = 224,
    CMD_CTX_OPEN_WITH_DIALOG = 225,
    CMD_CTX_UNPIN_QUICK = 226,
    CMD_CTX_EXPAND_COLLAPSE = 227,
    CMD_CTX_OPEN_ARCHIVE_HERE = 228,
    CMD_CTX_CHECK_LOCKS = 229,

    // Sort By & Group By Submenus
    CMD_SORT_NAME = 240,
    CMD_SORT_DATE = 241,
    CMD_SORT_TYPE = 242,
    CMD_SORT_SIZE = 243,
    CMD_SORT_ASC = 244,
    CMD_SORT_DESC = 245,
    CMD_GROUP_NONE = 246,
    CMD_GROUP_NAME = 247,
    CMD_GROUP_DATE = 248,
    CMD_GROUP_TYPE = 249,

    // New Submenu
    CMD_NEW_FOLDER_CTX = 250,
    CMD_NEW_TXT_FILE = 251,
    CMD_NEW_BMP_FILE = 252,
    CMD_NEW_PY_FILE = 253,
    CMD_NEW_MD_FILE = 254,
    CMD_GROUP_SIZE = 255,

    // Dynamic Range Bases for Emulated Submenus
    CMD_BASE_7ZIP = 300,          // 301..310
    CMD_BASE_OPENWITH = 320,      // 320..349
    CMD_BASE_SENDTO = 350,        // 350..399
    CMD_BASE_REG_VERBS = 400,     // 400..499
    CMD_BASE_BREADCRUMB = 500,    // 500..699

    // Split View (Dual-pane Explorer)
    CMD_TOGGLE_SPLIT_VIEW = 800,
    CMD_SPLIT_SWAP_PANES  = 801,
    CMD_SPLIT_COPY_OTHER  = 802,
    CMD_SPLIT_MOVE_OTHER  = 803,
    CMD_SPLIT_SYNC_OTHER  = 804,
    CMD_PANE0_BACK        = 810,
    CMD_PANE0_FWD         = 811,
    CMD_PANE0_UP          = 812,
    CMD_PANE0_REFRESH     = 813,
    CMD_PANE0_ADDR        = 814,
    CMD_PANE0_COPY_OTHER  = 815,
    CMD_PANE0_MOVE_OTHER  = 816,
    CMD_PANE1_BACK        = 820,
    CMD_PANE1_FWD         = 821,
    CMD_PANE1_UP          = 822,
    CMD_PANE1_REFRESH     = 823,
    CMD_PANE1_ADDR        = 824,
    CMD_PANE1_COPY_OTHER  = 825,
    CMD_PANE1_MOVE_OTHER  = 826,
    CMD_NAV_RECENT_DIRS   = 827,
    CMD_PANE0_RECENT_DIRS = 828,
    CMD_PANE1_RECENT_DIRS = 829,

    // Integrated Per-Image Tools (Resize, Downscale, Target File Size, Flip, Convert)
    CMD_IMG_TOOL_MENU        = 830,
    CMD_IMG_TOGGLE_OVERWRITE = 831,
    CMD_IMG_SCALE_75         = 832,
    CMD_IMG_SCALE_50         = 833,
    CMD_IMG_SCALE_33         = 834,
    CMD_IMG_SCALE_25         = 835,
    CMD_IMG_SCALE_CUSTOM     = 836,
    CMD_IMG_MAXDIM_3840      = 837,
    CMD_IMG_MAXDIM_2560      = 838,
    CMD_IMG_MAXDIM_1920      = 839,
    CMD_IMG_MAXDIM_1280      = 840,
    CMD_IMG_MAXDIM_1024      = 841,
    CMD_IMG_MAXDIM_512       = 842,
    CMD_IMG_TARGET_5MB       = 843,
    CMD_IMG_TARGET_2MB       = 844,
    CMD_IMG_TARGET_1MB       = 845,
    CMD_IMG_TARGET_500KB     = 846,
    CMD_IMG_TARGET_250KB     = 847,
    CMD_IMG_TARGET_100KB     = 848,
    CMD_IMG_TARGET_CUSTOM    = 849,
    CMD_IMG_FLIP_H           = 850,
    CMD_IMG_FLIP_V           = 851,
    CMD_IMG_ROTATE_180       = 852,
    CMD_IMG_CONVERT_JPG_92   = 853,
    CMD_IMG_CONVERT_JPG_80   = 854,
    CMD_IMG_CONVERT_PNG      = 855,
    CMD_IMG_CONVERT_BMP      = 856,
    CMD_CLEAR_RECENT_DIRS    = 857,

    // LAN Ping Tool Auto-Refresh (Stage 8)
    CMD_LAN_PING_AUTOREFRESH = 860,
    CMD_LAN_PING_INTERVAL    = 861,
    CMD_LAN_PING_ONCE        = 862,

    // Backups & Rclone Sync Tab (Stage 9)
    CMD_TAB_BACKUPS          = 870,
    CMD_BACKUP_ADD_JOB       = 871,
    CMD_BACKUP_EDIT_JOB      = 872,
    CMD_BACKUP_DELETE_JOB    = 873,
    CMD_BACKUP_RUN_NOW       = 874,
    CMD_BACKUP_DRY_RUN       = 875,
    CMD_BACKUP_TOGGLE_ENABLE = 876,
    CMD_BACKUP_TOGGLE_AVAIL  = 877,
    CMD_BACKUP_CYCLE_SCHED   = 878,
    CMD_BACKUP_TOGGLE_RCLONE = 879,
    CMD_BACKUP_SELECT_JOB    = 880,
    CMD_BACKUP_RUN_ALL_DUE   = 881,
    CMD_BACKUP_EDIT_FILTERS  = 882,

    // FTP Support (Stage 10)
    CMD_FTP_CONNECT_DLG      = 890,
    CMD_FTP_BOOKMARKS_MENU   = 891,
    CMD_FTP_DISCONNECT       = 892,

    // Hardware Pro: USB TreeView & COM Ports Inspector
    CMD_HW_SUB_USB_COM           = 893,
    CMD_HW_SELECT_USB_NODE       = 894,
    CMD_HW_SELECT_COM_PORT       = 895,
    CMD_HW_TOGGLE_USB_NODE       = 896,
    CMD_HW_TOGGLE_USB_INTERFACES = 897,
    CMD_HW_REFRESH_USB_COM       = 898,
    CMD_HW_COPY_TEXT             = 899,

    CMD_BASE_RECENT_DIRS     = 900, // 900..949
    CMD_BASE_FTP_BOOKMARKS   = 950, // 950..989

    // Phase 1-5 Extended Commands
    CMD_HOME_EASY_ACCESS     = 990,
    CMD_HELP_SHORTCUTS       = 991,
    CMD_OPEN_SETTINGS_INI    = 992,
    CMD_TAB_NEW              = 993,
    CMD_TAB_CLOSE            = 994,
    CMD_TAB_NEXT             = 995,
    CMD_TAB_PREV             = 996,
    CMD_BATCH_RENAME         = 997,
    CMD_SEARCH_DUPLICATES    = 998,
    CMD_TOGGLE_THEME         = 999,
    CMD_VIEWER_COMPARE       = 1000,
    CMD_VIEWER_HISTOGRAM     = 1001,
    CMD_VIEWER_SLIDESHOW     = 1002,

    // CopyHandler-grade Transfer Engine & Queue ("Transfery")
    CMD_TAB_TRANSFERS            = 1010,
    CMD_XFER_PAUSE_RESUME_ACTIVE = 1011,
    CMD_XFER_CANCEL_ACTIVE       = 1012,
    CMD_XFER_PAUSE_ALL           = 1013,
    CMD_XFER_RESUME_ALL          = 1014,
    CMD_XFER_RETRY_ALL_FAILED    = 1015,
    CMD_XFER_CLEAR_FINISHED      = 1016,
    CMD_XFER_CYCLE_QUEUE_MODE    = 1017,
    CMD_XFER_CYCLE_CONFLICT      = 1018,
    CMD_XFER_CYCLE_BUFFER        = 1019,
    CMD_XFER_CYCLE_WORKERS       = 1020,
    CMD_XFER_CYCLE_VERIFY        = 1021,
    CMD_XFER_TOGGLE_PARTFILE     = 1022,
    CMD_XFER_TOGGLE_UNBUFFERED   = 1023,
    CMD_XFER_CYCLE_SPEED_LIMIT   = 1024,
    CMD_XFER_SELECT_JOB          = 1025,
    CMD_XFER_JOB_PAUSE_RESUME    = 1026,
    CMD_XFER_JOB_FORCE_START     = 1027,
    CMD_XFER_JOB_BUMP_TOP        = 1028,
    CMD_XFER_JOB_RETRY_FAILED    = 1029,
    CMD_XFER_JOB_CANCEL_REMOVE   = 1030,
    CMD_XFER_JOB_CYCLE_CONFLICT  = 1031,
    CMD_XFER_JOB_OPEN_DST        = 1032,
    CMD_XFER_NEW_TRANSFER_DLG    = 1033,
    CMD_CTX_PASTE_VERIFIED       = 1034,
    CMD_CTX_PASTE_NEXT_TO        = 1035,     // item menu: paste into the folder the item is in
    CMD_CTX_PASTE_INTO_FOLDER    = 1036,     // item menu on a folder: paste into that folder
    CMD_CTX_RESTORE_RECYCLE      = 1037,     // Recycle Bin ("Kosz"): restore selected item(s) to original path
    CMD_CTX_RESTORE_ALL_RECYCLE  = 1038,     // Recycle Bin ("Kosz"): restore all items
    CMD_CTX_EMPTY_RECYCLE_BIN    = 1039,     // Recycle Bin ("Kosz"): empty Recycle Bin across drives
    CMD_RIBBON_SCROLL_LEFT       = 1040,     // arrows at the ends of a ribbon that is wider than the window
    CMD_RIBBON_SCROLL_RIGHT      = 1041,

    // Player volume, and the settings group of the File tab
    CMD_MEDIA_MUTE               = 1042,     // speaker button of a media transport bar
    CMD_TOGGLE_MEDIA_EXTERNAL    = 1043,     // video / audio open in the system's default player
    CMD_MEDIA_OPEN_EXTERNAL      = 1079,     // a film the built-in player cannot play: open it in the system's player
    CMD_MEDIA_CONVERT            = 1118,     // ... or have ffmpeg make a copy of it that plays (MediaConvert.h)
    CMD_MEDIA_CONVERT_CANCEL     = 1119,
    CMD_UI_SCALE_MENU            = 1044,     // "UI scale" drop-down
    CMD_TOGGLE_WIN_E             = 1045,     // Win+E starts Explorer2 (per-user registry override, WinEOverride.h)
    CMD_TOGGLE_UPDATE_CHECK      = 1046,     // look for a newer release once a day (UpdateCheck.h)
    CMD_OPEN_RELEASES_PAGE       = 1047,     // status bar: the version / "new version" note
    CMD_UI_SCALE_UP              = 1048,
    CMD_UI_SCALE_DOWN            = 1049,
    CMD_BASE_UI_SCALE            = 1050,     // 1050..1069: the entries of the UI scale menu
    CMD_NAV_SECTIONS_MENU        = 1070,     // "sections of the navigation pane" drop-down
    CMD_BASE_NAV_SECTION         = 1071,     // 1071..1078: its entries, one per FileEngine::NavSection bit

    // The "Ustawienia" (Settings) tab
    CMD_TAB_SETTINGS             = 1080,
    CMD_LANG_SET_PL              = 1081,
    CMD_LANG_SET_EN              = 1082,
    CMD_TOGGLE_IMAGES_EXTERNAL   = 1083,     // pictures open in the system's default program
    CMD_TOGGLE_CONFIRM_DELETE    = 1084,     // ask before deleting (the switch the list's context menu has too)
    CMD_RIBBON_TABS_MENU         = 1085,     // "ribbon tabs" drop-down: which tabs the strip shows
    CMD_BASE_RIBBON_TAB          = 1086,     // 1086..1117: its entries, one per RibbonTab value

    // Full viewer: turning and cropping the picture, saved into the file
    CMD_VIEWER_ROTATE_LEFT       = 1120,
    CMD_VIEWER_ROTATE_RIGHT      = 1121,
    CMD_VIEWER_CROP              = 1122,     // starts the crop rectangle
    CMD_VIEWER_CROP_SAVE         = 1123,     // the file itself is replaced by the cropped picture
    CMD_VIEWER_CROP_SAVE_COPY    = 1124,     // the cropped picture goes into a new file next to it
    CMD_VIEWER_CROP_CANCEL       = 1125,
    CMD_VIEWER_PAGE_PREV         = 1126,     // the pages of a file that holds several pictures (TIFF)
    CMD_VIEWER_PAGE_NEXT         = 1127,

    // The "Schowek" (Clipboard) tab. The entry commands act on the entry whose id a card button carries
    // (m_hwActionArg), else on the selected one.
    CMD_TAB_CLIPBOARD            = 1130,
    CMD_CLIP_SELECT              = 1131,     // card hit: a click on an entry
    CMD_CLIP_COPY                = 1132,     // the entry goes back on the clipboard
    CMD_CLIP_SAVE_FILE           = 1133,     // a text or a picture becomes a file in the current folder
    CMD_CLIP_PIN                 = 1134,     // a pinned entry stays when the rest is cleared
    CMD_CLIP_DELETE              = 1135,
    CMD_CLIP_CLEAR               = 1136,     // every entry that is not pinned
    CMD_CLIP_TOGGLE_HISTORY      = 1137,     // keep a history at all

    // Status bar: the virtual memory indicator (MemoryWatch.h) and the entries of its menu
    CMD_MEMORY_MENU              = 1140,
    CMD_BASE_MEMORY_PROGRAM      = 1141      // 1141..1155: one per program listed
};

// Layout constants (in DIPs / pixels)
constexpr float kRibbonTabsHeight = 29.0f;
constexpr float kRibbonBodyHeight = 94.0f;
constexpr float kNavBarHeight = 36.0f;
constexpr float kStatusBarHeight = 24.0f;
constexpr float kDetailsHeaderHeight = 25.0f;
constexpr float kDetailsRowHeight = 22.0f;
constexpr float kScrollbarWidth = 14.0f;
constexpr float kFilmstripHeight = 84.0f;
constexpr float kSplitPaneHeaderHeight = 30.0f;

} // namespace Explorer2
