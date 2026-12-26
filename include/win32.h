#ifndef GOROS_WIN32_H
#define GOROS_WIN32_H

#include "types.h"
#include "pe64.h"

/* GOROS 2.4 - Win32 ABI tipleri, sabitleri ve API bildirimleri
 * Windows x64 (ms_abi) calling convention: RCX, RDX, R8, R9 + 32 byte shadow space.
 */

#define WINAPI   __attribute__((ms_abi))
#define WINAPIV  __attribute__((ms_abi))
#define CALLBACK __attribute__((ms_abi))
#define MSABI    __attribute__((ms_abi))
#define STDAPICALLTYPE __attribute__((ms_abi))
#define STDMETHODCALLTYPE __attribute__((ms_abi))



typedef void*           HANDLE;
typedef HANDLE          HWND;
typedef HANDLE          HMODULE;
typedef HMODULE         HINSTANCE;
typedef HANDLE          HDC;
typedef HANDLE          HGDIOBJ;
typedef HGDIOBJ         HPEN;
typedef HGDIOBJ         HBRUSH;
typedef HGDIOBJ         HFONT;
typedef HGDIOBJ         HBITMAP;
typedef HGDIOBJ         HICON;
typedef HGDIOBJ         HCURSOR;
typedef HANDLE          HMENU;
typedef HANDLE          HACCEL;
typedef HANDLE          HFILE;
typedef HANDLE          HLOCAL;
typedef HANDLE          HGLOBAL;
typedef HANDLE          HKEY;
typedef int16_t         SHORT;
typedef uint8_t         BYTE;
typedef uint8_t         BOOLEAN;
typedef uint16_t        WORD;
typedef uint16_t        ATOM;
typedef uint32_t        DWORD;
typedef uint32_t        UINT;
typedef int32_t         INT;
typedef int32_t         LONG;
typedef int64_t         LONG_PTR;
typedef uint64_t        ULONG_PTR;
typedef uint64_t        UINT_PTR;
typedef int64_t         INT_PTR;
typedef uint64_t        WPARAM;
typedef int64_t         LPARAM;
typedef int64_t         LRESULT;
typedef int32_t         BOOL;
typedef int32_t         HRESULT;
typedef uint32_t        ULONG;
typedef uint64_t        ULONGLONG;
typedef size_t          SIZE_T;
typedef DWORD*          LPDWORD;
typedef uint16_t        WCHAR;
typedef char            CHAR;
typedef WCHAR*          PWSTR;
typedef const WCHAR*    PCWSTR;
typedef CHAR*           PSTR;
typedef const CHAR*     PCSTR;
typedef uint32_t        COLORREF;
typedef void*           LPVOID;
typedef const void*     LPCVOID;
typedef LRESULT (CALLBACK *WNDPROC)(HWND, UINT, WPARAM, LPARAM);
typedef DWORD   (WINAPI *LPTHREAD_START_ROUTINE)(LPVOID);

#ifndef TRUE
#define TRUE  1
#define FALSE 0
#endif
#define NULL_HANDLE ((HANDLE)0)
#define INVALID_HANDLE_VALUE ((HANDLE)(int64_t)-1)
#define INVALID_FILE_SIZE 0xFFFFFFFFU

#define MAX_PATH 260
#define S_OK      0
#define E_FAIL    ((HRESULT)0x80004005)
#define E_POINTER ((HRESULT)0x80004003)
#define E_NOINTERFACE ((HRESULT)0x80004002)
#define SUCCEEDED(hr) ((HRESULT)(hr) >= 0)
#define FAILED(hr)    ((HRESULT)(hr) < 0)
#define HRESULT_FROM_WIN32(x) ((HRESULT)(int32_t)(0x80070000U | ((uint32_t)(x) & 0xFFFFU)))

/* Win32 hata kodlari */
#define ERROR_SUCCESS              0U
#define ERROR_FILE_NOT_FOUND       2U
#define ERROR_PATH_NOT_FOUND       3U
#define ERROR_ACCESS_DENIED        5U
#define ERROR_INVALID_HANDLE       6U
#define ERROR_NOT_ENOUGH_MEMORY    8U
#define ERROR_INVALID_PARAMETER    87U
#define ERROR_INSUFFICIENT_BUFFER  122U
#define ERROR_MOD_NOT_FOUND        126U
#define ERROR_PROC_NOT_FOUND       127U
#define ERROR_ALREADY_EXISTS       183U
#define ERROR_NO_MORE_FILES        18U
#define GMEM_FIXED                 0x0000
#define GMEM_ZEROINIT              0x0040
#define GMEM_MOVEABLE              0x0002
#define ERROR_MORE_DATA            234U
#define ERROR_CLASS_ALREADY_EXISTS 1410U
#define ERROR_TIMEOUT              1460U

/* Window messages */
#define WM_NULL                   0x0000
#define WM_CREATE                 0x0001
#define WM_DESTROY                0x0002
#define WM_MOVE                   0x0003
#define WM_SIZE                   0x0005
#define WM_ACTIVATE               0x0006
#define WM_SETFOCUS               0x0007
#define WM_KILLFOCUS              0x0008
#define WM_ENABLE                 0x000A
#define WM_SETTEXT                0x000C
#define WM_GETTEXT                0x000D
#define WM_GETTEXTLENGTH          0x000E
#define WM_PAINT                  0x000F
#define WM_CLOSE                  0x0010
#define WM_QUERYENDSESSION        0x0011
#define WM_QUIT                   0x0012
#define WM_ERASEBKGND             0x0014
#define WM_SHOWWINDOW             0x0018
#define WM_ACTIVATEAPP            0x001C
#define WM_FONTCHANGE             0x001D
#define WM_SETCURSOR              0x0020
#define WM_MOUSEACTIVATE          0x0021
#define WM_WINDOWPOSCHANGED       0x0047
#define WM_KEYDOWN                0x0100
#define WM_KEYUP                  0x0101
#define WM_CHAR                   0x0102
#define WM_DEADCHAR               0x0103
#define WM_SYSKEYDOWN             0x0104
#define WM_SYSKEYUP               0x0105
#define WM_SYSCHAR                0x0106
#define WM_UNICHAR                0x0109
#define WM_COMMAND                0x0111
#define WM_SYSCOMMAND             0x0112
#define WM_TIMER                  0x0113
#define WM_HSCROLL                0x0114
#define WM_VSCROLL                0x0115
#define WM_INITMENUPOPUP          0x0117
#define WM_MENUSELECT             0x011F
#define WM_MENUCHAR               0x0120
#define WM_ENTERIDLE              0x0121
#define WM_MOUSEMOVE              0x0200
#define WM_LBUTTONDOWN            0x0201
#define WM_LBUTTONUP              0x0202
#define WM_LBUTTONDBLCLK          0x0203
#define WM_RBUTTONDOWN            0x0204
#define WM_RBUTTONUP              0x0205
#define WM_RBUTTONDBLCLK          0x0206
#define WM_MBUTTONDOWN            0x0207
#define WM_MBUTTONUP              0x0208
#define WM_MOUSEWHEEL             0x020A
#define WM_PARENTNOTIFY           0x0210
#define WM_NCMOUSEMOVE            0x00A0
#define WM_NCLBUTTONDOWN          0x00A1
#define WM_NCLBUTTONUP            0x00A2
#define WM_NCRBUTTONDOWN          0x00A4
#define WM_NCRBUTTONUP            0x00A5
#define WM_NCDESTROY              0x0082
#define WM_NCCALCSIZE             0x0083
#define WM_NCHITTEST              0x0084
#define WM_NCPAINT                0x0085
#define WM_GETMINMAXINFO          0x0024
#define WM_SETFONT                0x0030
#define WM_GETFONT                0x0031
#define EM_SETSEL                 0x00B1
#define WM_CTLCOLORMSGBOX         0x0132
#define WM_CTLCOLOREDIT           0x0133
#define WM_CTLCOLORLISTBOX        0x0134
#define WM_CTLCOLORBTN            0x0135
#define WM_CTLCOLORDLG            0x0136
#define WM_CTLCOLORSCROLLBAR      0x0137
#define WM_CTLCOLORSTATIC         0x0138
#define WM_APP                    0x8000
#define WM_USER                   0x0400
#define PM_NOREMOVE               0x0000
#define PM_REMOVE                 0x0001
#define MK_LBUTTON                0x0001
#define MK_RBUTTON                0x0002
#define MK_SHIFT                  0x0004
#define MK_CONTROL                0x0008
#define SWP_NOSIZE                0x0001
#define SWP_NOMOVE                0x0002
#define SWP_NOZORDER              0x0004
#define SWP_NOACTIVATE            0x0010
#define DT_TOP                    0x00000000
#define DT_LEFT                   0x00000000
#define DT_CENTER                 0x00000001
#define DT_RIGHT                  0x00000002
#define DT_VCENTER                0x00000004
#define DT_SINGLELINE             0x00000020
#define DT_CALCRECT               0x00000400
#define HTCLIENT                  1
#define HTCAPTION                 2

/* Virtual keys */
#define VK_BACK      0x08
#define VK_TAB       0x09
#define VK_RETURN    0x0D
#define VK_SHIFT     0x10
#define VK_CONTROL   0x11
#define VK_MENU      0x12
#define VK_ESCAPE    0x1B
#define VK_SPACE     0x20
#define VK_PRIOR     0x21
#define VK_NEXT      0x22
#define VK_END       0x23
#define VK_HOME      0x24
#define VK_LEFT      0x25
#define VK_UP        0x26
#define VK_RIGHT     0x27
#define VK_DOWN      0x28
#define VK_DELETE    0x2E
#define VK_LWIN      0x5B
#define VK_F1        0x70
#define VK_F5        0x74
#define VK_F11       0x7A
#define VK_F12       0x7B

/* Window styles */
#define WS_OVERLAPPED        0x00000000UL
#define WS_POPUP             0x80000000UL
#define WS_CHILD             0x40000000UL
#define WS_MINIMIZE          0x20000000UL
#define WS_VISIBLE           0x10000000UL
#define WS_DISABLED          0x08000000UL
#define WS_CLIPSIBLINGS      0x04000000UL
#define WS_CLIPCHILDREN      0x02000000UL
#define WS_MAXIMIZE          0x01000000UL
#define WS_BORDER            0x00800000UL
#define WS_DLGFRAME          0x00400000UL
#define WS_VSCROLL           0x00200000UL
#define WS_HSCROLL           0x00100000UL
#define WS_SYSMENU           0x00080000UL
#define WS_THICKFRAME        0x00040000UL
#define WS_GROUP             0x00020000UL
#define WS_TABSTOP           0x00010000UL
#define WS_MINIMIZEBOX       0x00020000UL
#define WS_MAXIMIZEBOX       0x00010000UL
#define WS_OVERLAPPEDWINDOW  (WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_THICKFRAME | WS_MINIMIZEBOX | WS_MAXIMIZEBOX)
#define WS_CAPTION           (WS_BORDER | WS_DLGFRAME)
#define WS_CHILDWINDOW       WS_CHILD
#define WS_EX_CLIENTEDGE     0x00000200UL
#define WS_EX_STATICEDGE     0x00020000UL
#define WS_EX_TOOLWINDOW     0x00000080UL
#define WS_EX_TOPMOST        0x00000008UL

#define CW_USEDEFAULT ((int)0x80000000)

/* ShowWindow */
#define SW_HIDE            0
#define SW_SHOWNORMAL      1
#define SW_NORMAL          1
#define SW_SHOWMINIMIZED   2
#define SW_SHOWMAXIMIZED   3
#define SW_MAXIMIZE        3
#define SW_SHOWNOACTIVATE  4
#define SW_SHOW            5
#define SW_MINIMIZE        6
#define SW_SHOWMINNOACTIVE 7
#define SW_SHOWNA          8
#define SW_RESTORE         9
#define SW_SHOWDEFAULT     10

/* Class styles */
#define CS_VREDRAW       0x0001
#define CS_HREDRAW       0x0002
#define CS_DBLCLKS       0x0008
#define CS_OWNDC         0x0020
#define CS_CLASSDC       0x0040
#define CS_PARENTDC      0x0080

/* Button / Edit / Static styles */
#define BS_PUSHBUTTON    0x00000000UL
#define BS_DEFPUSHBUTTON 0x00000001UL
#define BS_CHECKBOX      0x00000002UL
#define BS_AUTOCHECKBOX  0x00000003UL
#define BS_RADIOBUTTON   0x00000004UL
#define BS_GROUPBOX      0x00000007UL
#define ES_AUTOHSCROLL   0x00000080UL
#define ES_AUTOVSCROLL   0x00000040UL
#define ES_CENTER        0x00000001UL
#define ES_RIGHT         0x00000002UL
#define ES_PASSWORD      0x00000020UL
#define ES_READONLY      0x00000800UL
#define SS_LEFT          0x00000000UL
#define SS_CENTER        0x00000001UL
#define SS_RIGHT         0x00000002UL
#define SS_CENTERIMAGE   0x00000200UL

/* MessageBox */
#define MB_OK                   0x00000000UL
#define MB_OKCANCEL             0x00000001UL
#define MB_ABORTRETRYIGNORE     0x00000002UL
#define MB_YESNOCANCEL          0x00000003UL
#define MB_YESNO                0x00000004UL
#define MB_ICONHAND             0x00000010UL
#define MB_ICONERROR            0x00000010UL
#define MB_ICONQUESTION         0x00000020UL
#define MB_ICONEXCLAMATION      0x00000030UL
#define MB_ICONWARNING          0x00000030UL
#define MB_ICONASTERISK         0x00000040UL
#define MB_ICONINFORMATION      0x00000040UL
#define IDOK                    1
#define IDCANCEL                2
#define IDABORT                 3
#define IDRETRY                 4
#define IDIGNORE                5
#define IDYES                   6
#define IDNO                    7

/* System metrics */
#define SM_CXSCREEN    0
#define SM_CYSCREEN    1
#define SM_CXVSCROLL   2
#define SM_CYHSCROLL   3
#define SM_CYCAPTION   4
#define SM_CXBORDER    5
#define SM_CYBORDER    6
#define SM_CXICON      11
#define SM_CYICON      12
#define SM_CXCURSOR    13
#define SM_CYCURSOR    14
#define SM_CXFULLSCREEN 16
#define SM_CYFULLSCREEN 17
#define SM_SWAPBUTTON  23

/* GDI / Stock objects */
#define WHITE_BRUSH      0
#define LTGRAY_BRUSH     1
#define GRAY_BRUSH       2
#define DKGRAY_BRUSH     3
#define BLACK_BRUSH      4
#define NULL_BRUSH       5
#define HOLLOW_BRUSH     5
#define WHITE_PEN        6
#define BLACK_PEN        7
#define NULL_PEN         8
#define OEM_FIXED_FONT   10
#define ANSI_FIXED_FONT  11
#define ANSI_VAR_FONT    12
#define SYSTEM_FONT      13
#define DEVICE_DEFAULT_FONT 14
#define DEFAULT_PALETTE  15
#define SYSTEM_FIXED_FONT 16
#define DEFAULT_GUI_FONT 17
#define DC_BRUSH         18
#define DC_PEN           19

#define COLOR_WINDOW         5
#define COLOR_WINDOWTEXT     8
#define COLOR_BTNFACE       15
#define COLOR_BTNTEXT       18
#define COLOR_HIGHLIGHT     13
#define COLOR_HIGHLIGHTTEXT 14
#define COLOR_GRAYTEXT      17
#define COLOR_HOTLIGHT      26
#define BLACKNESS           0x00000042
#define WHITENESS           0x00FF0062
#define SRCCOPY             0x00CC0020
#define RGB(r,g,b) ((COLORREF)(((uint32_t)(BYTE)(r)) | ((uint32_t)(BYTE)(g) << 8) | ((uint32_t)(BYTE)(b) << 16)))
#define GetRValue(c) ((BYTE)(c))
#define GetGValue(c) ((BYTE)(((uint16_t)(c)) >> 8))
#define GetBValue(c) ((BYTE)((c) >> 16))
#define MAKEWPARAM(low, high) ((WPARAM)(((uint32_t)(uint16_t)(low)) | (((uint32_t)(uint16_t)(high)) << 16)))
#define MAKELPARAM(low, high) ((LPARAM)(((uint32_t)(uint16_t)(low)) | (((uint32_t)(uint16_t)(high)) << 16)))

#define TRANSPARENT 1
#define OPAQUE      2
#define TA_LEFT     0
#define TA_CENTER   6
#define TA_RIGHT    2
#define TA_TOP      0
#define TA_BASELINE 24
#define FW_NORMAL   400
#define FW_BOLD     700
#define ANSI_CHARSET 0
#define OUT_TT_PRECIS 4
#define CLIP_DEFAULT_PRECIS 0
#define DEFAULT_QUALITY 0
#define DEFAULT_PITCH 0
#define FF_DONTCARE  0
#define LF_FACESIZE  32

/* Handle / window long indices */
#define GWL_WNDPROC    (-4)
#define GWL_HINSTANCE  (-6)
#define GWL_STYLE      (-16)
#define GWL_EXSTYLE    (-20)
#define GWL_USERDATA   (-21)
#define GWLP_WNDPROC   (-4)
#define GWLP_HINSTANCE (-6)
#define GWLP_ID        (-12)
#define GWLP_USERDATA  (-21)

/* File / memory flags */
#define GENERIC_READ        0x80000000UL
#define GENERIC_WRITE       0x40000000UL
#define GENERIC_EXECUTE     0x20000000UL
#define GENERIC_ALL         0x10000000UL
#define FILE_SHARE_READ     0x00000001UL
#define FILE_SHARE_WRITE    0x00000002UL
#define FILE_SHARE_DELETE   0x00000004UL
#define CREATE_NEW          1
#define CREATE_ALWAYS       2
#define OPEN_EXISTING       3
#define OPEN_ALWAYS         4
#define TRUNCATE_EXISTING   5
#define FILE_BEGIN          0
#define FILE_CURRENT        1
#define FILE_END            2
#define FILE_TYPE_UNKNOWN   0
#define FILE_TYPE_DISK      1
#define FILE_TYPE_CHAR      2
#define FILE_TYPE_PIPE      3
#define FILE_ATTRIBUTE_READONLY  0x00000001UL
#define FILE_ATTRIBUTE_DIRECTORY 0x00000010UL
#define FILE_ATTRIBUTE_NORMAL    0x00000080UL
#define INVALID_FILE_ATTRIBUTES  0xFFFFFFFFUL
#define STD_INPUT_HANDLE    ((DWORD)-10)
#define STD_OUTPUT_HANDLE   ((DWORD)-11)
#define STD_ERROR_HANDLE    ((DWORD)-12)

#define MEM_COMMIT          0x00001000UL
#define MEM_RESERVE         0x00002000UL
#define MEM_DECOMMIT        0x00004000UL
#define MEM_RELEASE         0x00008000UL
#define MEM_RESET           0x00080000UL
#define MEM_FREE            0x00010000UL
#define MEM_PRIVATE         0x00020000UL
#define MEM_IMAGE           0x10000000UL
#define PAGE_NOACCESS       0x00000001UL
#define PAGE_READONLY       0x00000002UL
#define PAGE_READWRITE      0x00000004UL
#define PAGE_WRITECOPY      0x00000008UL
#define PAGE_EXECUTE        0x00000010UL
#define PAGE_EXECUTE_READ   0x00000020UL
#define PAGE_EXECUTE_READWRITE 0x00000040UL
#define HEAP_CREATE_ENABLE_EXECUTE 0x00040000
#define HEAP_ZERO_MEMORY    0x00000008
#define HEAP_NO_SERIALIZE   0x00000001
#define HEAP_REALLOC_IN_PLACE_ONLY 0x00000010
#define LMEM_FIXED          0x0000
#define LMEM_ZEROINIT       0x0040
#define LPTR                (LMEM_FIXED | LMEM_ZEROINIT)

#define WAIT_OBJECT_0       0
#define WAIT_TIMEOUT        258
#define WAIT_ABANDONED      128
#define WAIT_FAILED         0xFFFFFFFFU
#define INFINITE            0xFFFFFFFFU

#define DLL_PROCESS_DETACH  0
#define DLL_PROCESS_ATTACH  1
#define DLL_THREAD_ATTACH   2
#define DLL_THREAD_DETACH   3

#define FVIRTKEY  0x01
#define FNOINVERT 0x02
#define FSHIFT    0x04
#define FCONTROL  0x08
#define FALT      0x10

/* Common structures */
typedef struct { LONG x; LONG y; } POINT;
typedef struct { LONG cx; LONG cy; } SIZE;
typedef struct { LONG left; LONG top; LONG right; LONG bottom; } RECT;

typedef struct
{
    HWND    hwnd;
    UINT    message;
    WPARAM  wParam;
    LPARAM  lParam;
    DWORD   time;
    POINT   pt;
    DWORD   lPrivate;
} MSG;

typedef struct
{
    UINT      cbSize;
    UINT      style;
    WNDPROC   lpfnWndProc;
    int       cbClsExtra;
    int       cbWndExtra;
    HINSTANCE hInstance;
    HICON     hIcon;
    HCURSOR   hCursor;
    HBRUSH    hbrBackground;
    PCWSTR    lpszMenuName;
    PCWSTR    lpszClassName;
    HICON     hIconSm;
} WNDCLASSEXW;

typedef struct
{
    UINT      cbSize;
    UINT      style;
    WNDPROC   lpfnWndProc;
    int       cbClsExtra;
    int       cbWndExtra;
    HINSTANCE hInstance;
    HICON     hIcon;
    HCURSOR   hCursor;
    HBRUSH    hbrBackground;
    PCSTR     lpszMenuName;
    PCSTR     lpszClassName;
    HICON     hIconSm;
} WNDCLASSEXA;

typedef struct
{
    HDC     hdc;
    BOOL    fErase;
    RECT    rcPaint;
    BOOL    fRestore;
    BOOL    fIncUpdate;
    BYTE    rgbReserved[32];
} PAINTSTRUCT;

typedef struct
{
    LONG     lfHeight;
    LONG     lfWidth;
    LONG     lfEscapement;
    LONG     lfOrientation;
    LONG     lfWeight;
    BYTE     lfItalic;
    BYTE     lfUnderline;
    BYTE     lfStrikeOut;
    BYTE     lfCharSet;
    BYTE     lfOutPrecision;
    BYTE     lfClipPrecision;
    BYTE     lfQuality;
    BYTE     lfPitchAndFamily;
    WCHAR    lfFaceName[LF_FACESIZE];
} LOGFONTW;

typedef struct
{
    LONG tmHeight;
    LONG tmAscent;
    LONG tmDescent;
    LONG tmInternalLeading;
    LONG tmExternalLeading;
    LONG tmAveCharWidth;
    LONG tmMaxCharWidth;
    LONG tmWeight;
    LONG tmOverhang;
    LONG tmDigitizedAspectX;
    LONG tmDigitizedAspectY;
    WCHAR tmFirstChar;
    WCHAR tmLastChar;
    WCHAR tmDefaultChar;
    WCHAR tmBreakChar;
    BYTE tmItalic;
    BYTE tmUnderlined;
    BYTE tmStruckOut;
    BYTE tmPitchAndFamily;
    BYTE tmCharSet;
} TEXTMETRICW;

typedef struct
{
    LPVOID  BaseAddress;
    LPVOID  AllocationBase;
    DWORD   AllocationProtect;
    WORD    PartitionId;
    uint64_t RegionSize;
    DWORD   State;
    DWORD   Protect;
    DWORD   Type;
} MEMORY_BASIC_INFORMATION;

typedef struct
{
    WORD  wProcessorArchitecture;
    WORD  wReserved;
    DWORD dwPageSize;
    LPVOID lpMinimumApplicationAddress;
    LPVOID lpMaximumApplicationAddress;
    uint64_t dwActiveProcessorMask;
    DWORD dwNumberOfProcessors;
    DWORD dwProcessorType;
    DWORD dwAllocationGranularity;
    WORD wProcessorLevel;
    WORD wProcessorRevision;
} SYSTEM_INFO;

typedef struct
{
    DWORD LowPart;
    LONG  HighPart;
} FILETIME;

typedef struct
{
    DWORD cb;
    PSTR  lpReserved;
    PSTR  lpDesktop;
    PSTR  lpTitle;
    DWORD dwX, dwY, dwXSize, dwYSize;
    DWORD dwXCountChars, dwYCountChars;
    DWORD dwFillAttribute;
    DWORD dwFlags;
    WORD  wShowWindow;
    WORD  cbReserved2;
    BYTE* lpReserved2;
    HANDLE hStdInput, hStdOutput, hStdError;
} STARTUPINFOA;

typedef struct
{
    DWORD  cb;
    PWSTR  lpReserved;
    PWSTR  lpDesktop;
    PWSTR  lpTitle;
    DWORD  dwX, dwY, dwXSize, dwYSize;
    DWORD  dwXCountChars, dwYCountChars;
    DWORD  dwFillAttribute;
    DWORD  dwFlags;
    WORD   wShowWindow;
    WORD   cbReserved2;
    BYTE*  lpReserved2;
    HANDLE hStdInput, hStdOutput, hStdError;
} STARTUPINFOW;

typedef struct
{
    BYTE fVirt;
    WORD key;
    WORD cmd;
} ACCEL;

typedef struct
{
    DWORD dwFileAttributes;
    FILETIME ftCreationTime;
    FILETIME ftLastAccessTime;
    FILETIME ftLastWriteTime;
    DWORD nFileSizeHigh;
    DWORD nFileSizeLow;
    DWORD dwReserved0;
    DWORD dwReserved1;
    WCHAR cFileName[MAX_PATH];
    WCHAR cAlternateFileName[14];
} WIN32_FIND_DATAW;

/* ==================== Win32 runtime ==================== */

void   win32_runtime_init(GOROS_PEB* peb, GOROS_TEB* teb, const char* cmdline,
                          uint64_t heap_base, uint64_t heap_size);
int      win32_is_builtin_dll(const char* dll_name);
uint64_t win32_resolve_import(const char* dll_name, const char* func_name);
uint32_t win32_get_last_error(void);
void   win32_set_last_error(uint32_t err);
void   win32_exit_process_notify(int exit_code) GOROS_NORETURN;
void*  win32_heap_alloc(size_t bytes, int zero);
int    win32_heap_free(void* ptr);
void*  win32_heap_realloc(void* ptr, size_t bytes);

/* PE modul yukleyici (kernel/loader/pe64.c) */
typedef struct win32_module
{
    char              name[64];         /* kucuk harf, uzantisiz veya .dll */
    char              path[256];        /* VFS yolu */
    uint64_t          base;             /* yuklenme taban adresi */
    uint64_t          image_size;
    uint64_t          entry;
    uint64_t          export_dir_rva;
    uint32_t          export_dir_size;
    uint32_t          ref_count;
    int               is_dll;
    struct win32_module* next;
} win32_module_t;

int     pe64_validate(const uint8_t* data, size_t size);
int     pe64_load_module(const char* path, int is_dll, win32_module_t** out_module);
int     pe64_load_from_memory(const uint8_t* data, size_t size, const char* cmdline, pe64_image_info_t* out_info);
int     pe64_load_from_vfs(const char* path, pe64_image_info_t* out_info);
int     pe64_exec(const char* path, int* out_exit_code);
win32_module_t* pe64_find_module(const char* name);
win32_module_t* pe64_find_module_by_base(uint64_t base);
uint64_t pe64_get_proc(win32_module_t* module, const char* func_name);
uint64_t pe64_resolve_export(const char* dll_name, const char* func_name);
const char* win32_module_dir(void);

/* ==================== user32 / gdi32 iletisim ==================== */

void win32_wm_post_message(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
void win32_wm_pump_input(void);
void win32_wm_paint_pending(void);
void win32_gdi_draw_window(HWND hwnd);

#endif /* GOROS_WIN32_H */
