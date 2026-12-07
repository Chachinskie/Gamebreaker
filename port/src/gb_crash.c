/*
 * The crash report: what is written when the game dies on a fault of the
 * program's own (an access violation, a divide by zero, a stack overflow, an
 * illegal instruction, an abort).
 *
 *   logs\crash <date time>.txt   what happened and where, a few KB. No folder
 *                                paths, no game data, and of other programs
 *                                only the known overlays by name. The newest
 *                                10 are kept.
 *   logs\game.log                one line: [CRASH] ... report: <file name>, and
 *                                a second one when the function has a name
 *
 * Then the game puts back what it changed (controller motors, the sound level,
 * Windows' Sticky Keys shortcut), lets a save that is being written finish,
 * and ends with the exception's code as its exit code.
 *
 * How it works. A last-chance filter runs on the thread that faulted. That
 * thread may be out of stack, or may hold any lock in the program, so the
 * filter only copies what it alone can see (the exception, the processor
 * context, the guest registers) and wakes a writer thread made at start-up.
 * The writer does the rest while the faulting thread waits, at most 15 s.
 *
 * The report's header and the log line must not need a lock the faulting
 * thread could hold. So up to there the writer uses no C runtime stream, no
 * heap and no loader call: the log is already open, the text is built in a
 * static buffer, and the report is opened with NtCreateFile on a path made at
 * start-up (CreateFile converts its path on the heap). Everything after the
 * log line is in order of risk, and a step that hangs costs only the steps
 * after it.
 *
 * Function names come from Windows' dbghelp, which uses the heap and the
 * loader. They are looked up on a third thread, which runs beside the rest and
 * is waited for at most 6 s: without it the report has the bare addresses.
 */
#include <windows.h>
#include <winternl.h>
#define COBJMACROS
#include <d3d11.h>
#include <dbghelp.h>
#include <io.h>         /* _get_osfhandle */
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "xbox_memory_layout.h"     /* toolkit: RECOMP_TLS */
#include "gb_crash.h"
#include "gb_log.h"
#include "gb_mods.h"
#include "gb_overlay.h"
#include "gb_save.h"
#include "gb_vsh_gpu.h"

#if defined(__MINGW32__)
/* dbghelp's calls for inlined functions: in the library, not in this
 * compiler's header. */
DWORD WINAPI SymAddrIncludeInlineTrace(HANDLE, DWORD64);
BOOL  WINAPI SymQueryInlineTrace(HANDLE, DWORD64, DWORD, DWORD64, DWORD64, LPDWORD, LPDWORD);
BOOL  WINAPI SymFromInlineContext(HANDLE, DWORD64, ULONG, PDWORD64, PSYMBOL_INFO);
BOOL  WINAPI SymGetLineFromInlineContextW(HANDLE, DWORD64, ULONG, DWORD64, PDWORD, PIMAGEHLP_LINEW64);
#endif
#if defined(_MSC_VER) && !defined(__clang__)
#include <intrin.h>
#define RETURN_ADDRESS() ((uintptr_t)_ReturnAddress())
#else
#define RETURN_ADDRESS() ((uintptr_t)__builtin_return_address(0))
#endif

/* The guest register file (toolkit, xbox_memory_layout.c). */
extern RECOMP_TLS uint32_t g_eax, g_ecx, g_edx, g_esp;
extern RECOMP_TLS uint32_t g_ebx, g_esi, g_edi, g_ebp;
extern ptrdiff_t g_xbox_mem_offset;
extern uint32_t g_xbox_code_lo, g_xbox_code_hi;
extern volatile uint32_t g_icall_trace[16];     /* the last indirect calls, of every thread */
extern volatile uint32_t g_icall_trace_idx;

int  gb_d3d11_flip_count(void);     /* gb_d3d11.c: pictures shown so far */
int  gb_d3d11_scene_3d(void);       /* gb_d3d11.c: the last pictures were a 3D scene */
int  gb_game_hz(void);              /* recomp_manual.c: the game's step rate */
void gb_pad_shutdown(void);         /* gb_pad.c */
void gb_bgsound_shutdown(void);     /* gb_bgsound.c */
int  gb_sticky_restore_nowait(void);/* gb_sticky.c */

#define CODE_ABORT    0xE0474201ul
#define KEEP          10            /* reports kept in a folder of dated ones */
#define WRITER_MS     15000         /* the faulting thread waits this long */
#define NAMES_MS      6000          /* ... of which the names may take this long */
#define FRAMES        32
#define NAME_LEN      29            /* "crash 2026-11-22 14-05-33.txt" */

/* ── what the filter leaves for the writer ────────────────── */

static volatile LONG     s_owner;       /* the first thread to fault; 0 until then */
static DWORD             s_code;
static const char       *s_what;        /* set when there was no exception */
static EXCEPTION_RECORD  s_rec;
static CONTEXT           s_ctx;
static uintptr_t         s_where;       /* the fault, or where a report without one was asked for */
static uintptr_t         s_stack_end;   /* of the thread that faulted */
static uint32_t          s_reg[8];      /* guest eax ebx ecx edx esi edi esp ebp */

/* ── made at start-up ─────────────────────────────────────── */

typedef LONG (NTAPI *CreateFileFn)(PHANDLE, ACCESS_MASK, OBJECT_ATTRIBUTES *, IO_STATUS_BLOCK *,
                                   PLARGE_INTEGER, ULONG, ULONG, ULONG, ULONG, PVOID, ULONG);
typedef LONG (NTAPI *QueryMemoryFn)(HANDLE, PVOID, int, PVOID, SIZE_T, PSIZE_T);

static CreateFileFn  s_nt_create;
static QueryMemoryFn s_nt_query;
static HANDLE    s_writer, s_go, s_done;
static DWORD     s_writer_tid, s_main_tid, s_executor_tid, s_window_tid, s_names_tid;
static HANDLE    s_flush_go, s_flush_done;
static HANDLE    s_names_go, s_names_done;
static ULONGLONG s_started;

static WCHAR     s_nt_dir[MAX_PATH + 16];   /* \??\<the reports' folder> */
static WCHAR     s_nt_path[MAX_PATH + 96];
static char      s_file_name[80];           /* the report's own name, no folder */
static int       s_dated;                   /* s_file_name is made when the crash comes */
static WCHAR     s_oldest[NAME_LEN + 1];    /* goes when a new report has been written */

static enum { LOG_NONE, LOG_OWN, LOG_SHARED, LOG_LIVE } s_log_kind;
static HANDLE    s_log;
static char      s_live[4096];              /* LOG_LIVE: written by the flush thread */
static volatile LONG s_live_len;

static uintptr_t s_exe, s_exe_end;
static DWORD     s_exe_stamp, s_exe_size, s_pdb_age;
static GUID      s_pdb_guid;
static WCHAR     s_windows[MAX_PATH];       /* \Device\...\Windows\ */
static size_t    s_windows_len;

/* ── text, without the C runtime ──────────────────────────── */

typedef struct {
    char *buf;
    size_t cap, len;
} Out;

static char s_report_text[65536];
static Out  s_report = { s_report_text, sizeof s_report_text, 0 };

static void put(Out *o, const char *s)
{
    while (*s && o->len < o->cap)
        o->buf[o->len++] = *s++;
}

static void put_hex(Out *o, uint64_t v, int digits)
{
    char t[17];
    int i;
    for (i = 0; i < digits; i++)
        t[i] = "0123456789ABCDEF"[(v >> (4 * (digits - 1 - i))) & 15];
    t[digits] = 0;
    put(o, t);
}

/* As few digits as the value needs. */
static void put_hex_short(Out *o, uint64_t v)
{
    int digits = 1;
    while (digits < 16 && (v >> (4 * digits)))
        digits++;
    put(o, "0x");
    put_hex(o, v, digits);
}

static void put_dec(Out *o, uint64_t v, int min_digits)
{
    char t[24];
    int at = (int)sizeof t - 1;
    t[at] = 0;
    do {
        t[--at] = (char)('0' + v % 10);
        v /= 10;
        min_digits--;
    } while (at > 0 && (v || min_digits > 0));
    put(o, t + at);
}

/* ── files, without the heap ──────────────────────────────── */

static size_t wlen(const WCHAR *s)
{
    size_t n = 0;
    while (s[n])
        n++;
    return n;
}

/* The reports' folder, or a file in it when `name` is not NULL (plain ASCII). */
static HANDLE nt_open(const char *name, ACCESS_MASK access, ULONG disposition, ULONG options)
{
    OBJECT_ATTRIBUTES oa;
    IO_STATUS_BLOCK io;
    UNICODE_STRING path;
    HANDLE h = NULL;
    size_t n = wlen(s_nt_dir);

    if (!s_nt_create || !n)
        return NULL;
    memcpy(s_nt_path, s_nt_dir, n * sizeof(WCHAR));
    if (name) {
        s_nt_path[n++] = L'\\';
        while (*name && n < sizeof s_nt_path / sizeof s_nt_path[0])
            s_nt_path[n++] = (WCHAR)(unsigned char)*name++;
    }
    path.Buffer = s_nt_path;
    path.Length = path.MaximumLength = (USHORT)(n * sizeof(WCHAR));
    InitializeObjectAttributes(&oa, &path, OBJ_CASE_INSENSITIVE, NULL, NULL);
    if (s_nt_create(&h, access | SYNCHRONIZE, &oa, &io, NULL, FILE_ATTRIBUTE_NORMAL,
                    FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, disposition,
                    options | FILE_SYNCHRONOUS_IO_NONALERT, NULL, 0) < 0)
        return NULL;
    return h;
}

static void log_text(const Out *o)
{
    DWORD n;
    if (s_log_kind == LOG_OWN || s_log_kind == LOG_SHARED)
        WriteFile(s_log, o->buf, (DWORD)o->len, &n, NULL);
    else if (s_log_kind == LOG_LIVE && s_live_len + o->len <= sizeof s_live) {
        /* A pipe nobody empties would hold the writer: the flush thread has it. */
        LONG at = InterlockedExchangeAdd(&s_live_len, (LONG)o->len);
        if (at + o->len <= sizeof s_live)
            memcpy(s_live + at, o->buf, o->len);
    }
}

/* ── where, and what ──────────────────────────────────────── */

/* Programs that draw into games or capture them, by the module they load into
 * them. Only these are named: any other module that is neither the game's nor
 * Windows' is counted, because its name can give away what the player runs. */
static const struct { const char *module, *program; } s_known[] = {
    { "gameoverlayrenderer64.dll",  "Steam overlay" },
    { "discordhook64.dll",          "Discord overlay" },
    { "nvspcap64.dll",              "NVIDIA overlay and capture" },
    { "nvcamera64.dll",             "NVIDIA Ansel" },
    { "amdihk64.dll",               "AMD overlay and capture" },
    { "rtsshooks64.dll",            "RivaTuner Statistics Server (MSI Afterburner)" },
    { "graphics-hook64.dll",        "OBS game capture" },
    { "reshade64.dll",              "ReShade" },
    { "specialk64.dll",             "Special K" },
    { "gamepanelexternalhook.dll",  "Xbox Game Bar" },
    { "igo64.dll",                  "EA overlay" },
    { "owclient.dll",               "Overwolf" },
    { "owexplorer.dll",             "Overwolf" },
    { "fraps64.dll",                "Fraps" },
    { "bdcam64.dll",                "Bandicam" },
    { "nahimicosd.dll",             "Nahimic" },
    /* Outside the Windows folder, a name of Windows' own is one of these too. */
    { "d3d11.dll",                  "a stand-in for a Windows module" },
    { "dxgi.dll",                   "a stand-in for a Windows module" },
    { "d3dcompiler_47.dll",         "a stand-in for a Windows module" },
    { "xinput1_4.dll",              "a stand-in for a Windows module" },
    { "winmm.dll",                  "a stand-in for a Windows module" },
    { "version.dll",                "a stand-in for a Windows module" },
    { "dbghelp.dll",                "a stand-in for a Windows module" },
};
#define KNOWN       (sizeof s_known / sizeof s_known[0])
#define STAND_INS   7       /* the last ones: they count only outside the Windows folder */

typedef struct {
    char name[64];          /* without a folder; "" when it could not be read */
    int  windows;           /* it lies in the Windows folder */
    int  known;             /* its place in s_known, -1 if it has none */
} Module;

/* The module loaded at an address. Neither the heap nor the loader is asked. */
static void module_at(uintptr_t at, Module *m)
{
    union { UNICODE_STRING name; BYTE room[2048]; } f;
    size_t chars = 0, base, i, k;

    m->name[0] = 0;
    m->windows = 0;
    m->known = -1;
    if (s_nt_query && s_windows_len
            && s_nt_query(GetCurrentProcess(), (PVOID)at, 2, &f, sizeof f, NULL) >= 0 && f.name.Buffer)
        chars = f.name.Length / sizeof(WCHAR);
    if (!chars)
        return;
    for (i = 0; i < s_windows_len && i < chars; i++) {
        WCHAR a = f.name.Buffer[i], b = s_windows[i];
        if (a >= L'A' && a <= L'Z') a = (WCHAR)(a + 32);
        if (b >= L'A' && b <= L'Z') b = (WCHAR)(b + 32);
        if (a != b)
            break;
    }
    m->windows = i == s_windows_len;
    for (base = chars; base > 0 && f.name.Buffer[base - 1] != L'\\'; base--)
        ;
    for (i = 0; base < chars && i < sizeof m->name - 1; base++, i++)
        m->name[i] = f.name.Buffer[base] > 32 && f.name.Buffer[base] < 127 ? (char)f.name.Buffer[base] : '?';
    m->name[i] = 0;
    for (k = 0; k < KNOWN && m->known < 0; k++) {
        const char *w = s_known[k].module;
        for (i = 0; w[i]; i++) {
            char c = m->name[i];
            if (c >= 'A' && c <= 'Z') c = (char)(c + 32);
            if (c != w[i])
                break;
        }
        if (!w[i] && !m->name[i] && !(m->windows && k >= KNOWN - STAND_INS))
            m->known = (int)k;
    }
}

/* "gamebreaker.exe+0x1234". A module of Windows (the graphics driver is one)
 * or a known overlay is named, any other is not. */
static void put_where(Out *o, uintptr_t at)
{
    MEMORY_BASIC_INFORMATION mi;
    Module m;

    if (at >= s_exe && at < s_exe_end) {
        put(o, "gamebreaker.exe+");
        put_hex_short(o, at - s_exe);
        return;
    }
    if (!VirtualQuery((void *)at, &mi, sizeof mi) || mi.State != MEM_COMMIT || mi.Type != MEM_IMAGE) {
        put(o, "an address outside any program");
        return;
    }
    module_at(at, &m);
    if (m.known >= 0)
        put(o, s_known[m.known].module);
    else
        put(o, m.windows ? m.name : "a module that is not part of Windows or the game");
    put(o, "+");
    put_hex_short(o, at - (uintptr_t)mi.AllocationBase);
}

static const char *code_name(DWORD code)
{
    static const struct { DWORD code; const char *name; } names[] = {
        { 0xC0000005, "access violation" },
        { 0xC0000006, "a file in use could not be read" },
        { 0xC00000FD, "stack overflow" },
        { 0xC0000094, "divide by zero" },
        { 0xC0000095, "integer overflow" },
        { 0xC000001D, "illegal instruction" },
        { 0xC0000096, "privileged instruction" },
        { 0xC000008C, "array bounds exceeded" },
        { 0xC000008E, "floating-point divide by zero" },
        { 0xC0000090, "invalid floating-point operation" },
        { 0xC0000025, "exception that could not continue" },
        { 0x80000001, "guard page" },
        { 0x80000002, "misaligned access" },
        { 0x80000003, "breakpoint" },
        { 0xE06D7363, "C++ exception" },
        { 0xC06D007E, "missing module" },
        { 0xC06D007F, "missing function in a module" },
    };
    size_t i;
    if (s_what)
        return s_what;
    for (i = 0; i < sizeof names / sizeof names[0]; i++)
        if (names[i].code == code)
            return names[i].name;
    return "exception";
}

/* "access violation at gamebreaker.exe+0x1234 (exit code 0xC0000005)" */
static void put_summary(Out *o)
{
    put(o, code_name(s_code));
    put(o, " at ");
    put_where(o, s_where);
    put(o, " (exit code 0x");
    put_hex(o, s_code, 8);
    put(o, ")");
}

static void put_header(Out *o, const SYSTEMTIME *t)
{
    static const char *const names[8] = { "eax", "ebx", "ecx", "edx", "esi", "edi", "esp", "ebp" };
    DWORD tid = (DWORD)s_owner;
    int i;

    /* The launcher shows the first line. */
    put_summary(o);
    put(o, "\r\n\r\nGamebreaker " GB_VERSION_STR);
#if defined(__clang__)
    put(o, " (clang ");
    put_dec(o, __clang_major__, 1);
    put(o, ".");
    put_dec(o, __clang_minor__, 1);
#else
    put(o, " (MSVC ");
    put_dec(o, _MSC_VER, 1);
#endif
    put(o, ")\r\nprogram: stamp ");
    put_hex(o, s_exe_stamp, 8);
    put(o, ", size ");
    put_hex_short(o, s_exe_size);
    put(o, ", symbols ");
    put_hex(o, s_pdb_guid.Data1, 8);
    put(o, "-");
    put_hex(o, s_pdb_guid.Data2, 4);
    put(o, "-");
    put_hex(o, s_pdb_guid.Data3, 4);
    put(o, "-");
    for (i = 0; i < 8; i++) {
        put_hex(o, s_pdb_guid.Data4[i], 2);
        if (i == 1)
            put(o, "-");
    }
    put(o, " age ");
    put_dec(o, s_pdb_age, 1);
    put(o, "\r\nwhen: ");
    put_dec(o, t->wYear, 4);
    put(o, "-");
    put_dec(o, t->wMonth, 2);
    put(o, "-");
    put_dec(o, t->wDay, 2);
    put(o, " ");
    put_dec(o, t->wHour, 2);
    put(o, ":");
    put_dec(o, t->wMinute, 2);
    put(o, ":");
    put_dec(o, t->wSecond, 2);
    put(o, ", ");
    put_dec(o, (GetTickCount64() - s_started) / 1000, 1);
    put(o, " s after the start, ");
    put_dec(o, (uint64_t)(unsigned)gb_d3d11_flip_count(), 1);
    put(o, " pictures shown\r\nwhat: ");
    put(o, code_name(s_code));
    put(o, ", code 0x");
    put_hex(o, s_code, 8);
    if (!s_what && (s_code == 0xC0000005 || s_code == 0xC0000006) && s_rec.NumberParameters >= 2) {
        uint64_t at = (uint64_t)s_rec.ExceptionInformation[1];
        uint64_t rel = at - (uint64_t)g_xbox_mem_offset;
        put(o, s_rec.ExceptionInformation[0] == 8 ? ", running address "
               : s_rec.ExceptionInformation[0] ? ", writing address " : ", reading address ");
        put_hex_short(o, at);
        if (g_xbox_mem_offset && rel < 0x100000000ull) {
            put(o, " (guest address 0x");
            put_hex(o, rel, 8);
            put(o, ")");
        }
    }
    put(o, "\r\nwhere: ");
    put_where(o, s_where);
    put(o, "\r\nthread: ");
    put(o, tid == s_main_tid ? "main" : tid == s_executor_tid ? "executor"
           : tid == s_window_tid ? "window" : s_reg[6] ? "guest" : "other");
    put(o, ", id ");
    put_dec(o, tid, 1);
    put(o, "\r\nguest registers, as last stored:");
    for (i = 0; i < 8; i++) {
        put(o, " ");
        put(o, names[i]);
        put(o, "=");
        put_hex(o, s_reg[i], 8);
    }
    put(o, "\r\n");
}

/* ── the game's state ─────────────────────────────────────── */

static int read_words(uint32_t guest, uint32_t *to, int words)
{
    SIZE_T n = 0;
    return g_xbox_mem_offset && ReadProcessMemory(GetCurrentProcess(),
               (LPCVOID)((uintptr_t)g_xbox_mem_offset + guest), to, (size_t)words * 4, &n)
        ? (int)(n / 4) : 0;
}

/* The guest's return addresses: every word of its stack that points into its
 * code, in the form stackwalk.py reads. Addresses only. */
static void put_guest_stack(Out *o)
{
    uint32_t at = s_reg[6] & ~3u, sp[256];
    int shown = 0, piece, i, have;

    if (!s_reg[6] || !g_xbox_code_hi) {
        put(o, "guest stack: none (this thread does not run the game's code)\r\n");
        return;
    }
    put(o, "guest stack, words that point into the game's code (slot, word), innermost first:\r\n");
    for (piece = 0; piece < 8 && shown < 24; piece++) {
        /* up to the end of a 1 KB step, so that a step never crosses a page */
        int want = (int)((0x400 - (at & 0x3FF)) / 4);
        have = read_words(at, sp, want);
        for (i = 0; i < have && shown < 24; i++) {
            if (sp[i] <= g_xbox_code_lo || sp[i] >= g_xbox_code_hi)
                continue;
            put(o, "GS ");
            put_hex(o, at + (uint32_t)i * 4, 8);
            put(o, " ");
            put_hex(o, sp[i], 8);
            put(o, "\r\n");
            shown++;
        }
        if (have < want)
            break;
        at += (uint32_t)want * 4;
    }
    if (!shown)
        put(o, "(none)\r\n");
}

static void put_state(Out *o)
{
    uint32_t i, from = g_icall_trace_idx;
    int cls = gb_overlay_movie_class(), n = gb_mods_count();

    put(o, "last indirect calls, oldest first, all threads mixed:");
    for (i = 0; i < 16; i++) {
        put(o, " ");
        put_hex(o, g_icall_trace[(from + i) & 15], 8);
    }
    put(o, "\r\nstate: ");
    if (gb_d3d11_flip_count() > 0) {            /* the getters below are ready by then */
        put(o, gb_d3d11_scene_3d() ? "3D scene, " : "no 3D scene, ");
        put_dec(o, (uint64_t)gb_game_hz(), 1);
        put(o, " steps a second, vertex programs on the ");
        put(o, gb_vsh_gpu_on() ? "graphics card, " : "processor, ");
    } else
        put(o, "no picture yet, ");
    put(o, cls == 1 ? "last movie: title or main menu, " : cls ? "last movie: another, " : "no movie yet, ");
    put_dec(o, (uint64_t)(n > 0 ? n : 0), 1);
    put(o, n == 1 ? " mod in use\r\n" : " mods in use\r\n");
}

/* ── the modules ──────────────────────────────────────────── */

static int peek(uintptr_t at, void *to, size_t size)
{
    SIZE_T n = 0;
    return ReadProcessMemory(GetCurrentProcess(), (LPCVOID)at, to, size, &n) && n == size;
}

/* " 1.2.3.4": the file version in a loaded module's resources. */
static void put_version(Out *o, uintptr_t base)
{
    IMAGE_DOS_HEADER dos;
    IMAGE_NT_HEADERS64 nt;
    IMAGE_RESOURCE_DIRECTORY dir;
    IMAGE_RESOURCE_DIRECTORY_ENTRY e;
    IMAGE_RESOURCE_DATA_ENTRY data;
    DWORD words[64], off = 0;
    uintptr_t res;
    int level, i, n;

    if (!peek(base, &dos, sizeof dos) || !peek(base + (DWORD)dos.e_lfanew, &nt, sizeof nt)
            || !nt.OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_RESOURCE].VirtualAddress)
        return;
    res = base + nt.OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_RESOURCE].VirtualAddress;
    for (level = 0; level < 3; level++) {       /* the type, then any name, then any language */
        if (!peek(res + off, &dir, sizeof dir))
            return;
        n = dir.NumberOfNamedEntries + dir.NumberOfIdEntries;
        for (i = 0; i < n && i < 64; i++) {
            if (!peek(res + off + sizeof dir + (size_t)i * sizeof e, &e, sizeof e))
                return;
            if (level || e.Name == 16)          /* RT_VERSION */
                break;
        }
        if (i == n || i == 64 || (level < 2) != ((e.OffsetToData & 0x80000000u) != 0))
            return;
        off = e.OffsetToData & 0x7FFFFFFFu;
    }
    if (!peek(res + off, &data, sizeof data) || data.Size < sizeof words
            || !peek(base + data.OffsetToData, words, sizeof words))
        return;
    for (i = 0; i < 60; i++)
        if (words[i] == 0xFEEF04BDu) {          /* VS_FIXEDFILEINFO */
            put(o, " ");
            put_dec(o, words[i + 2] >> 16, 1);
            put(o, ".");
            put_dec(o, words[i + 2] & 0xFFFF, 1);
            put(o, ".");
            put_dec(o, words[i + 3] >> 16, 1);
            put(o, ".");
            put_dec(o, words[i + 3] & 0xFFFF, 1);
            return;
        }
}

static int is_display_driver(const Module *m)
{
    static const char *const starts[] = { "nvwgf2um", "atidxx64", "amdxx64", "igd10", "igd11", "d3d10warp" };
    size_t i, k;
    for (k = 0; m->windows && k < sizeof starts / sizeof starts[0]; k++) {
        for (i = 0; starts[k][i] && (m->name[i] == starts[k][i] || m->name[i] + 32 == starts[k][i]); i++)
            ;
        if (!starts[k][i])
            return 1;
    }
    return 0;
}

/* What is loaded into the game, found by walking its memory. (Windows' own
 * listings take the loader's lock, and dbghelp's fails on a busy PC.) */
static void put_modules(Out *o)
{
    MEMORY_BASIC_INFORMATION mi;
    uintptr_t at = 0, last = 0;
    unsigned others = 0, shown = 0;
    Module m;

    while (VirtualQuery((void *)at, &mi, sizeof mi)) {
        uintptr_t next = (uintptr_t)mi.BaseAddress + mi.RegionSize;
        uintptr_t base = (uintptr_t)mi.AllocationBase;
        if (mi.State == MEM_COMMIT && mi.Type == MEM_IMAGE && base != last) {
            last = base;
            if (base != s_exe) {
                module_at(base, &m);
                if (m.known >= 0) {
                    put(o, "loaded into the game: ");
                    put(o, s_known[m.known].program);
                    put(o, " (");
                    put(o, s_known[m.known].module);
                    put_version(o, base);
                    put(o, ")\r\n");
                    shown++;
                } else if (is_display_driver(&m)) {
                    put(o, "graphics driver: ");
                    put(o, m.name);
                    put_version(o, base);
                    put(o, "\r\n");
                } else if (!m.windows)
                    others++;
            }
        }
        if (next <= at)
            break;
        at = next;
    }
    if (!shown)
        put(o, "no known overlay is loaded into the game\r\n");
    put_dec(o, others, 1);
    put(o, others == 1 ? " other module not from Windows\r\n" : " other modules not from Windows\r\n");
}

/* ── the calls that led there, and their names ────────────── */

static HANDLE        s_file;                /* the report */
static uintptr_t     s_pc[FRAMES + 8];      /* innermost first */
static volatile LONG s_frames;              /* how many, once the walk is done */
static volatile LONG s_frames_put;          /* whoever sets it writes them */

/* Up the host stack of the thread that faulted, which waits meanwhile. The
 * program's own unwind tables lead the way; nothing is asked of dbghelp. */
static void walk(void)
{
    static CONTEXT c;
    int n = 0, i, skip = 0;

    c = s_ctx;
    while (n < (int)(sizeof s_pc / sizeof s_pc[0])) {
        DWORD64 base = 0, frame = 0, was = c.Rsp;
        PVOID data = NULL;
        RUNTIME_FUNCTION *f;

        s_pc[n++] = (uintptr_t)c.Rip;
        if ((c.Rsp & 7) || c.Rsp >= s_stack_end)
            break;
        f = RtlLookupFunctionEntry(c.Rip, &base, NULL);
        if (f)
            RtlVirtualUnwind(0, base, c.Rip, f, &c, &data, &frame, NULL);
        else {
            /* A function without a table calls nothing, so it can only be the
             * innermost; a call to a bad address looks the same. */
            uintptr_t up;
            if (n > 1 || !peek((uintptr_t)c.Rsp, &up, sizeof up))
                break;
            c.Rip = up;
            c.Rsp += 8;
        }
        if (!c.Rip || c.Rsp <= was || c.Rsp > s_stack_end)
            break;
    }
    /* Without an exception the report's own calls come first. */
    for (i = 0; s_what && i < n && !skip; i++)
        if (s_pc[i] == s_where)
            skip = i;
    for (i = 0; i + skip < n; i++)
        s_pc[i] = s_pc[i + skip];
    n -= skip;
    InterlockedExchange(&s_frames, n > FRAMES ? FRAMES : n);
}

static int hex8(const char *s, uint32_t *v)
{
    int i;
    *v = 0;
    for (i = 0; i < 8; i++) {
        char c = s[i];
        if (c >= '0' && c <= '9') *v = *v << 4 | (uint32_t)(c - '0');
        else if (c >= 'A' && c <= 'F') *v = *v << 4 | (uint32_t)(c - 'A' + 10);
        else return 0;
    }
    return 1;
}

/* The lifted function and the guest block that a line of the lifted C is in:
 * the last "void sub_XXXXXXXX(" and "loc_XXXXXXXX:" up to that line. The names
 * are addresses; nothing else is taken from the file. */
static int lifted_at(const WCHAR *path, DWORD line, uint32_t *fn, uint32_t *block)
{
    static char chunk[65536];
    char head[24];
    DWORD got, i, row = 1, have = 0;
    uint32_t v;
    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE)
        return 0;
    *fn = *block = 0;
    while (row <= line && ReadFile(h, chunk, sizeof chunk, &got, NULL) && got)
        for (i = 0; i < got && row <= line; i++) {
            if (chunk[i] != '\n') {
                if (have < sizeof head)
                    head[have++] = chunk[i];
                continue;
            }
            if (have >= 18 && !memcmp(head, "void sub_", 9) && hex8(head + 9, &v)) {
                *fn = v;
                *block = 0;
            } else if (have >= 13 && !memcmp(head, "loc_", 4) && head[12] == ':' && hex8(head + 4, &v))
                *block = v;
            have = 0;
            row++;
        }
    CloseHandle(h);
    return *fn != 0;
}

/* What is known of one function on the stack. */
typedef struct {
    char name[96];          /* "" when there is none */
    char file[64];          /* the source file, without a folder */
    DWORD line;
    uint32_t fn, block;     /* the lifted function and guest block; 0 when there is none */
} Func;

static void func_take(Func *f, const SYMBOL_INFO *sym, const IMAGEHLP_LINEW64 *src)
{
    size_t i, base = 0;
    const WCHAR *p = src ? src->FileName : NULL;

    memset(f, 0, sizeof *f);
    for (i = 0; sym && i < sizeof f->name - 1 && sym->Name[i]; i++)
        f->name[i] = sym->Name[i] > 32 && sym->Name[i] < 127 ? sym->Name[i] : '?';
    if (!p)
        return;
    for (i = 0; p[i]; i++)
        if (p[i] == L'\\' || p[i] == L'/')
            base = i + 1;
    for (i = 0; i < sizeof f->file - 1 && p[base + i]; i++)
        f->file[i] = p[base + i] > 32 && p[base + i] < 127 ? (char)p[base + i] : '?';
    f->line = src->LineNumber;
}

/* A file of the lifted game: recomp_0012.c. */
static int is_lifted(const char *file)
{
    int i;
    if (strncmp(file, "recomp_", 7))
        return 0;
    for (i = 7; file[i] >= '0' && file[i] <= '9'; i++)
        ;
    return i > 7 && !strcmp(file + i, ".c");
}

static void put_func(Out *o, const Func *f)
{
    put(o, f->name[0] ? f->name : "(no name)");
    if (f->file[0]) {
        put(o, " (");
        put(o, f->file);
        put(o, ":");
        put_dec(o, f->line, 1);
        put(o, ")");
    }
    if (f->fn) {
        put(o, ", lifted sub_");
        put_hex(o, f->fn, 8);
        if (f->block) {
            put(o, ", nearest guest block 0x");
            put_hex(o, f->block, 8);
        }
    }
}

/* "sub_0012ABCD, guest block 0x0012AC10", or the host's name for it. */
static void put_short(Out *o, const Func *f)
{
    if (!f->fn) {
        put(o, f->name);
        return;
    }
    put(o, "sub_");
    put_hex(o, f->fn, 8);
    if (f->block) {
        put(o, ", guest block 0x");
        put_hex(o, f->block, 8);
    }
}

static void put_frames_head(Out *o, int named)
{
    put(o, named ? "\r\ncalls, innermost first:\r\n" : "\r\ncalls, innermost first (no names could be looked up):\r\n");
}

static void put_frame_at(Out *o, int i)
{
    put_dec(o, (uint64_t)i, 2);
    put(o, " ");
    put_where(o, s_pc[i]);
}

/* The calls without names: what the writer falls back on. */
static void put_bare_frames(Out *o)
{
    LONG n = s_frames, i;
    put_frames_head(o, 0);
    for (i = 0; i < n; i++) {
        put_frame_at(o, (int)i);
        put(o, "\r\n");
    }
    if (!n)
        put(o, "(the stack could not be followed)\r\n");
}


static void names(void)
{
    static char text[32768], line_text[512];
    static Func first, lifted, own;     /* the innermost; of the lifted game; of the program */
    static union { SYMBOL_INFO s; char room[sizeof(SYMBOL_INFO) + 256]; } sym;
    Out o = { text, sizeof text, 0 }, line = { line_text, sizeof line_text, 0 };
    HANDLE me = GetCurrentProcess();
    LONG i, n;
    DWORD got;
    int named = 0;

    walk();
    n = s_frames;
    put_frames_head(&o, 1);
    for (i = 0; i < n; i++) {
        /* A return address is the instruction after the call. */
        DWORD64 at = s_pc[i] - (i > 0 || s_what ? 1 : 0), off = 0;
        DWORD inlined = 0, ctx = 0, idx = 0, k, col = 0;

        put_frame_at(&o, (int)i);
        if (s_pc[i] < s_exe || s_pc[i] >= s_exe_end) {      /* dbghelp knows the program only */
            put(&o, "\r\n");
            continue;
        }
        inlined = SymAddrIncludeInlineTrace(me, at);
        if (inlined && !SymQueryInlineTrace(me, at, 0, at, at, &ctx, &idx))
            inlined = 0;
        for (k = 0; k <= inlined && k <= 16; k++) {
            IMAGEHLP_LINEW64 src;
            Func f;
            BOOL ok, has_line;

            memset(&src, 0, sizeof src);
            src.SizeOfStruct = sizeof src;
            sym.s.SizeOfStruct = sizeof(SYMBOL_INFO);
            sym.s.MaxNameLen = 255;
            off = 0;
            if (k < inlined) {                              /* innermost first, the real one last */
                ok = SymFromInlineContext(me, at, ctx + k, &off, &sym.s);
                has_line = SymGetLineFromInlineContextW(me, at, ctx + k, 0, &col, &src);
            } else {
                ok = SymFromAddr(me, at, &off, &sym.s);
                has_line = SymGetLineFromAddrW64(me, at, &col, &src);
            }
            func_take(&f, ok ? &sym.s : NULL, has_line ? &src : NULL);
            if (ok)
                named = 1;
            /* Only the innermost function of the game is looked up in the
             * lifted files; the files are large. */
            if (!lifted.fn && is_lifted(f.file)) {
                if (!lifted_at(src.FileName, f.line, &f.fn, &f.block)) {
                    /* The lifted C is gone: the host's name still says it. */
                    f.block = 0;
                    if (strncmp(f.name, "sub_", 4) || !hex8(f.name + 4, &f.fn))
                        f.fn = 0;
                }
                lifted = f;
            }
            if (i == 0 && k == 0)
                first = f;
            if (ok && !own.name[0])
                own = f;
            put(&o, k ? "\r\n   in " : " ");
            put_func(&o, &f);
            if (k < inlined)
                put(&o, ", inlined");
            else if (ok && off) {
                put(&o, " +");
                put_hex_short(&o, off);
            }
        }
        put(&o, "\r\n");
    }
    if (!n)
        put(&o, "(the stack could not be followed)\r\n");
    if (!named || InterlockedExchange(&s_frames_put, 1))
        return;                             /* the writer does it without names, or has done it */

    if (lifted.fn) {
        put(&o, "game code: ");
        put_short(&o, &lifted);
        if (lifted.file[0]) {
            put(&o, " (");
            put(&o, lifted.file);
            put(&o, ":");
            put_dec(&o, lifted.line, 1);
            put(&o, ")");
        }
        put(&o, "; the block is approximate\r\n");
    }
    if (s_file)
        WriteFile(s_file, o.buf, (DWORD)o.len, &got, NULL);

    /* The log's second line. It goes with the same report. */
    line.len = 0;
    put(&line, "[CRASH] ");
    put(&line, code_name(s_code));
    put(&line, " in ");
    if (first.name[0])
        put_short(&line, &first);
    else
        put_where(&line, s_where);
    if (!first.fn && (lifted.fn || !first.name[0])) {
        put(&line, ", called from ");
        put_short(&line, lifted.fn ? &lifted : &own);
    }
    put(&line, " (exit code 0x");
    put_hex(&line, s_code, 8);
    put(&line, ")");
    if (s_file) {
        put(&line, "; report: ");
        put(&line, s_file_name);
    }
    put(&line, "\r\n");
    log_text(&line);
}

static DWORD WINAPI names_thread(LPVOID unused)
{
    (void)unused;
    for (;;) {
        WaitForSingleObject(s_names_go, INFINITE);
        names();
        SetEvent(s_names_done);
    }
    return 0;
}

/* ── the writer ───────────────────────────────────────────── */


static void write_report(void)
{
    static char line_text[512];
    Out line = { line_text, sizeof line_text, 0 };
    SYSTEMTIME t;
    HANDLE f;
    DWORD n;
    size_t header;

    GetLocalTime(&t);
    if (s_dated) {
        Out name = { s_file_name, sizeof s_file_name - 1, 0 };
        put(&name, "crash ");
        put_dec(&name, t.wYear, 4);
        put(&name, "-");
        put_dec(&name, t.wMonth, 2);
        put(&name, "-");
        put_dec(&name, t.wDay, 2);
        put(&name, " ");
        put_dec(&name, t.wHour, 2);
        put(&name, "-");
        put_dec(&name, t.wMinute, 2);
        put(&name, "-");
        put_dec(&name, t.wSecond, 2);
        put(&name, ".txt");
        s_file_name[name.len] = 0;
    }

    /* The report's header. */
    put_header(&s_report, &t);
    f = nt_open(s_file_name, FILE_GENERIC_WRITE, FILE_OVERWRITE_IF, FILE_NON_DIRECTORY_FILE);
    if (!f) {                           /* the folder may not be there yet */
        HANDLE dir = nt_open(NULL, FILE_LIST_DIRECTORY, FILE_OPEN_IF, FILE_DIRECTORY_FILE);
        if (dir)
            CloseHandle(dir);
        f = nt_open(s_file_name, FILE_GENERIC_WRITE, FILE_OVERWRITE_IF, FILE_NON_DIRECTORY_FILE);
    }
    if (f && (!WriteFile(f, s_report.buf, (DWORD)s_report.len, &n, NULL) || n != s_report.len)) {
        CloseHandle(f);                 /* a full disk: say that there is none */
        f = NULL;
    }
    s_file = f;
    header = s_report.len;

    /* The log's line. In a log shared with a C runtime stream the last write
     * may have stopped in the middle of a line. */
    if (s_log_kind == LOG_SHARED)
        put(&line, "\r\n");
    put(&line, "[CRASH] ");
    put_summary(&line);
    put(&line, f ? "; report: " : "; no report could be written");
    if (f)
        put(&line, s_file_name);
    put(&line, "\r\n");
    log_text(&line);

    /* What the game was doing and what is loaded into it, still without a
     * lock; then the names, beside everything that follows. */
    put(&s_report, "\r\n");
    put_guest_stack(&s_report);
    put_state(&s_report);
    put_modules(&s_report);
    if (f)
        WriteFile(f, s_report.buf + header, (DWORD)(s_report.len - header), &n, NULL);
    SetEvent(s_names_go);

    /* Put back what the game changed. The steps that only wait on an event
     * come first; the last two go into Windows and may need a lock. */
    {
        gb_bgsound_shutdown();          /* at most 1.5 s */
        gb_save_wait_idle(3000);        /* a save cut short would be a damaged save */
        gb_sticky_restore_nowait();
        gb_pad_shutdown();
    }

    /* The names, or the calls without them. */
    WaitForSingleObject(s_names_done, NAMES_MS);
    if (!InterlockedExchange(&s_frames_put, 1)) {
        header = s_report.len;
        put_bare_frames(&s_report);
        if (f)
            WriteFile(f, s_report.buf + header, (DWORD)(s_report.len - header), &n, NULL);
    }

    /* Keep ten: the oldest goes now that there is a new one. */
    if (f && s_oldest[0]) {
        char old[NAME_LEN + 1];
        HANDLE h;
        int i;
        for (i = 0; i <= NAME_LEN; i++)
            old[i] = (char)s_oldest[i];
        h = nt_open(old, DELETE, FILE_OPEN, FILE_NON_DIRECTORY_FILE | FILE_DELETE_ON_CLOSE);
        if (h)
            CloseHandle(h);
    }

    /* What is still in stderr's buffer, if the stream's lock is free. */
    SetEvent(s_flush_go);
    WaitForSingleObject(s_flush_done, 500);
}

static DWORD WINAPI writer_thread(LPVOID unused)
{
    (void)unused;
    for (;;) {
        WaitForSingleObject(s_go, INFINITE);
        write_report();
        SetEvent(s_done);
    }
    return 0;
}

static DWORD WINAPI flush_thread(LPVOID unused)
{
    (void)unused;
    for (;;) {
        DWORD n;
        WaitForSingleObject(s_flush_go, INFINITE);
        fflush(stderr);
        if (s_live_len)
            WriteFile(s_log, s_live, s_live_len < (LONG)sizeof s_live ? (DWORD)s_live_len
                                                                      : (DWORD)sizeof s_live, &n, NULL);
        SetEvent(s_flush_done);
    }
    return 0;
}

/* ── the faulting thread ──────────────────────────────────── */

/* The first thread to fault goes on; everything else ends here. */
static void take_over(DWORD code)
{
    LONG me = (LONG)GetCurrentThreadId();
    LONG was = InterlockedCompareExchange(&s_owner, me, 0);

    if (!was) {
        s_code = code;
        return;
    }
    if (was == me || (DWORD)me == s_writer_tid)     /* the handling itself failed */
        TerminateProcess(GetCurrentProcess(), s_code ? s_code : code);
    if ((DWORD)me == s_names_tid)                   /* the report goes on without names */
        SetEvent(s_names_done);
    for (;;)                                        /* another thread: the program is ending */
        Sleep(INFINITE);
}

static void wait_and_end(void)
{
    HANDLE h[2];

    s_reg[0] = g_eax;
    s_reg[1] = g_ebx;
    s_reg[2] = g_ecx;
    s_reg[3] = g_edx;
    s_reg[4] = g_esi;
    s_reg[5] = g_edi;
    s_reg[6] = g_esp;
    s_reg[7] = g_ebp;
    s_stack_end = (uintptr_t)((NT_TIB *)NtCurrentTeb())->StackBase;
    h[0] = s_done;
    h[1] = s_writer;        /* gone already when the fault came while the program was ending */
    SetEvent(s_go);
    WaitForMultipleObjects(2, h, FALSE, WRITER_MS);
    for (;;)
        TerminateProcess(GetCurrentProcess(), s_code);
}

static LONG WINAPI crash_filter(EXCEPTION_POINTERS *ep)
{
    take_over(ep->ExceptionRecord->ExceptionCode);
    s_rec = *ep->ExceptionRecord;
    s_ctx = *ep->ContextRecord;
    s_where = (uintptr_t)s_ctx.Rip;
    wait_and_end();
    return EXCEPTION_EXECUTE_HANDLER;
}

static DECLSPEC_NOINLINE void report_now(DWORD code, const char *what, uintptr_t where)
{
    take_over(code);
    s_what = what;
    s_where = where;
    RtlCaptureContext(&s_ctx);
    wait_and_end();
}

DECLSPEC_NOINLINE void gb_crash_report_now(unsigned long code, const char *what)
{
    report_now((DWORD)code, what, RETURN_ADDRESS());
}

/* abort() calls this first, with no lock held. Reporting from here instead of
 * raising an exception means nobody's handler up the stack can swallow it. */
static void __cdecl on_abort(int sig)
{
    (void)sig;
    report_now(CODE_ABORT, "program abort", RETURN_ADDRESS());
}

void gb_crash_name_thread(int which)
{
    if (which == GB_THREAD_WINDOW)
        s_window_tid = GetCurrentThreadId();
}


/* After every picture: is the graphics device still there? Without one the
 * game would go on behind a picture that never changes again. */
DECLSPEC_NOINLINE void gb_crash_frame(long hr, struct ID3D11Device *device, int executor)
{
    static unsigned pictures;

    if (executor) {
        if (!pictures)
            s_executor_tid = GetCurrentThreadId();
        /* Graphics drivers and overlays put a filter of their own in place. */
        if (++pictures == 120 && s_writer) {
            LPTOP_LEVEL_EXCEPTION_FILTER was = SetUnhandledExceptionFilter(crash_filter);
            (void)was;
        }
    }
    /* Now and then without Present's word for it: a minimised window shows
     * nothing. */
    if (executor && hr >= 0 && device && pictures % 64 == 0)
        hr = ID3D11Device_GetDeviceRemovedReason(device);
    if (hr < 0 && ((HRESULT)hr == DXGI_ERROR_DEVICE_REMOVED || (HRESULT)hr == DXGI_ERROR_DEVICE_RESET
                   || (HRESULT)hr == DXGI_ERROR_DEVICE_HUNG || (HRESULT)hr == DXGI_ERROR_DRIVER_INTERNAL_ERROR)) {
        HRESULT why = device ? ID3D11Device_GetDeviceRemovedReason(device) : S_OK;
        report_now((DWORD)(why != S_OK ? why : (HRESULT)hr), "graphics device lost", RETURN_ADDRESS());
    }
}

/* The C runtime refused a call. The compiler's start-up code has it carry on
 * (the call returns an error), and so does this; it only leaves a line, a few
 * times at most. With no handler at all the program would be ended at once. */
static void __cdecl on_invalid(const wchar_t *expr, const wchar_t *func, const wchar_t *file,
                               unsigned line, uintptr_t unused)
{
    static volatile LONG said;
    void *frames[16];
    uintptr_t from = 0;
    USHORT i, n;

    (void)expr; (void)func; (void)file; (void)line; (void)unused;
    if (s_owner || InterlockedIncrement(&said) > 4)
        return;
    n = RtlCaptureStackBackTrace(1, 16, frames, NULL);
    for (i = 0; i < n && !from; i++)
        if ((uintptr_t)frames[i] >= s_exe && (uintptr_t)frames[i] < s_exe_end)
            from = (uintptr_t)frames[i] - s_exe;
    if (from)
        gb_log("[GB] the C runtime refused a call (invalid parameter) from gamebreaker.exe+0x%llX; "
               "the game carries on\n", (unsigned long long)from);
    else
        gb_log("[GB] the C runtime refused a call (invalid parameter) from another module; "
               "the game carries on\n");
}

/* ── start-up ─────────────────────────────────────────────── */

/* The program's own stamp and the identity of its symbols, from its headers. */
static void read_own_headers(void)
{
    const BYTE *base = (const BYTE *)GetModuleHandleW(NULL);
    const IMAGE_NT_HEADERS64 *nt =
        (const IMAGE_NT_HEADERS64 *)(base + ((const IMAGE_DOS_HEADER *)base)->e_lfanew);
    const IMAGE_DATA_DIRECTORY *dd = &nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_DEBUG];
    DWORD i;

    s_exe = (uintptr_t)base;
    s_exe_size = nt->OptionalHeader.SizeOfImage;
    s_exe_end = s_exe + s_exe_size;
    s_exe_stamp = nt->FileHeader.TimeDateStamp;
    if (!dd->VirtualAddress)
        return;
    for (i = 0; i < dd->Size / sizeof(IMAGE_DEBUG_DIRECTORY); i++) {
        const IMAGE_DEBUG_DIRECTORY *e = (const IMAGE_DEBUG_DIRECTORY *)(base + dd->VirtualAddress) + i;
        const BYTE *cv = base + e->AddressOfRawData;
        if (e->Type != IMAGE_DEBUG_TYPE_CODEVIEW || !e->AddressOfRawData || e->SizeOfData < 24
                || memcmp(cv, "RSDS", 4))
            continue;
        memcpy(&s_pdb_guid, cv + 4, sizeof s_pdb_guid);
        memcpy(&s_pdb_age, cv + 20, sizeof s_pdb_age);
        return;
    }
}

/* The device path of the Windows folder, as file mappings are named. */
static void find_windows(void)
{
    static union { UNICODE_STRING name; BYTE room[2048]; } f;
    size_t n;
    int cut;

    if (!s_nt_query || s_nt_query(GetCurrentProcess(), (PVOID)GetModuleHandleW(L"ntdll.dll"), 2,
                                  &f, sizeof f, NULL) < 0 || !f.name.Buffer)
        return;
    /* ...\Windows\System32\ntdll.dll: two names off the end */
    n = f.name.Length / sizeof(WCHAR);
    for (cut = 0; cut < 2; cut++) {
        while (n > 0 && f.name.Buffer[n - 1] != L'\\')
            n--;
        if (cut == 0 && n > 0)
            n--;
    }
    if (n > 1 && n < sizeof s_windows / sizeof s_windows[0]) {
        memcpy(s_windows, f.name.Buffer, n * sizeof(WCHAR));
        s_windows_len = n;
    }
}

static int is_report_name(const char *s)
{
    static const char shape[] = "crash 0000-00-00 00-00-00.txt";
    int i;
    for (i = 0; i < NAME_LEN; i++)
        if (shape[i] == '0' ? (s[i] < '0' || s[i] > '9') : s[i] != shape[i])
            return 0;
    return s[NAME_LEN] == 0;
}

/* At most ten reports here, and which one is the oldest of a full ten. The
 * names sort by age. */
static void prune(const char *dir)
{
    static char names[256][NAME_LEN + 1];
    WIN32_FIND_DATAA fd;
    char path[MAX_PATH + 40];
    HANDLE h;
    int count = 0, i, drop;

    snprintf(path, sizeof path, "%s\\crash *.txt", dir);
    h = FindFirstFileA(path, &fd);
    if (h == INVALID_HANDLE_VALUE)
        return;
    do {
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && is_report_name(fd.cFileName) && count < 256)
            memcpy(names[count++], fd.cFileName, NAME_LEN + 1);
    } while (FindNextFileA(h, &fd));
    FindClose(h);
    qsort(names, (size_t)count, sizeof names[0], (int (*)(const void *, const void *))strcmp);
    drop = count > KEEP ? count - KEEP : 0;
    for (i = 0; i < drop; i++) {
        snprintf(path, sizeof path, "%s\\%s", dir, names[i]);
        DeleteFileA(path);
    }
    if (count - drop == KEEP)
        for (i = 0; i <= NAME_LEN; i++)
            s_oldest[i] = (WCHAR)names[drop][i];
}

/* The reports' folder: GB_LOG_DIR, else beside a redirected log and named
 * after it (nothing is removed there), else logs in the game's folder. */
static void choose_place(void)
{
    const char *want = getenv("GB_LOG_DIR");
    char dir[MAX_PATH], full[MAX_PATH];
    WCHAR wide[MAX_PATH];
    int unc;

    s_dated = 1;
    if (want && want[0])
        snprintf(dir, sizeof dir, "%s", want);
    else if (gb_log_redirected() == GB_LOG_FILE_GIVEN && gb_log_path()[0]) {
        char *base, *dot;
        size_t n;
        snprintf(dir, sizeof dir, "%s", gb_log_path());
        base = strrchr(dir, '\\');
        if (!base)
            return;
        *base++ = 0;
        dot = strrchr(base, '.');
        if (dot)
            *dot = 0;
        n = strlen(base);
        if (n > 7 && !_stricmp(base + n - 7, "_stderr"))    /* the scripts' <name>_stderr.txt */
            base[n - 7] = 0;
        snprintf(s_file_name, sizeof s_file_name - 1, "%.60s_crash.txt", base);
        for (n = 0; s_file_name[n]; n++)
            if ((unsigned char)s_file_name[n] > 126)        /* the name goes in as plain ASCII */
                s_file_name[n] = '_';
        s_dated = 0;
    } else
        snprintf(dir, sizeof dir, "logs");
    if (!GetFullPathNameA(dir, sizeof full, full, NULL))
        return;
    if (s_dated)
        prune(full);
    if (!MultiByteToWideChar(CP_ACP, 0, full, -1, wide, MAX_PATH))
        return;
    /* The same path as Windows' own calls name it inside: \??\C:\... or
     * \??\UNC\server\... */
    unc = wide[0] == L'\\' && wide[1] == L'\\';
    memcpy(s_nt_dir, unc ? L"\\??\\UNC" : L"\\??\\", unc ? sizeof L"\\??\\UNC" : sizeof L"\\??\\");
    {
        size_t at = wlen(s_nt_dir), from = unc ? 1 : 0, n = wlen(wide);
        while (n > from && wide[n - 1] == L'\\')            /* no backslash at the end */
            n--;
        memcpy(s_nt_dir + at, wide + from, (n - from) * sizeof(WCHAR));
        s_nt_dir[at + n - from] = 0;
    }
}

static void choose_log(void)
{
    switch (gb_log_redirected()) {
    case GB_LOG_FILE_GIVEN:             /* the C runtime writes through this same handle */
        s_log = GetStdHandle(STD_ERROR_HANDLE);
        s_log_kind = LOG_SHARED;
        break;
    case GB_LOG_LIVE:
        s_log = GetStdHandle(STD_ERROR_HANDLE);
        s_log_kind = LOG_LIVE;
        break;
    default:                            /* game.log: an append handle of its own */
        if (!gb_log_path()[0])
            return;
        s_log = CreateFileA(gb_log_path(), FILE_APPEND_DATA | SYNCHRONIZE,
                            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                            OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        if (s_log != INVALID_HANDLE_VALUE)
            s_log_kind = LOG_OWN;
        break;
    }
}

/* Names and source lines come from gamebreaker.pdb beside the program. The
 * program names the file without a folder, so the search path must say where;
 * it also keeps Windows from looking anywhere else.
 *
 * Only the program itself is handed over. Left to list the modules on its own,
 * SymInitialize asks for every process on the PC and fails when one starts at
 * that moment (seen once in about forty starts on a busy PC). */
static void init_symbols(void)
{
    static WCHAR exe[MAX_PATH];
    static WCHAR dir[2 * MAX_PATH + 8];
    DWORD n = GetModuleFileNameW(NULL, dir, MAX_PATH);

    memcpy(exe, dir, sizeof exe);
    while (n > 0 && n < MAX_PATH && dir[n - 1] != L'\\')
        n--;
    if (n == 0 || n >= MAX_PATH)
        return;
    dir[n - 1] = 0;
    SymSetOptions(SYMOPT_DEFERRED_LOADS | SYMOPT_UNDNAME | SYMOPT_LOAD_LINES | SYMOPT_FAIL_CRITICAL_ERRORS);
    if (SymInitializeW(GetCurrentProcess(), dir, FALSE))
        SymLoadModuleExW(GetCurrentProcess(), NULL, exe, NULL, (DWORD64)s_exe, s_exe_size, NULL, 0);
}


void gb_crash_arm(void)
{
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    ULONG guarantee = 16 * 1024;
    HANDLE flush, who;

    s_started = GetTickCount64();
    s_main_tid = GetCurrentThreadId();
    s_nt_create = (CreateFileFn)(void (*)(void))GetProcAddress(ntdll, "NtCreateFile");
    s_nt_query = (QueryMemoryFn)(void (*)(void))GetProcAddress(ntdll, "NtQueryVirtualMemory");
    read_own_headers();
    find_windows();
    choose_place();
    choose_log();
    init_symbols();

    s_go = CreateEventW(NULL, FALSE, FALSE, NULL);
    s_done = CreateEventW(NULL, TRUE, FALSE, NULL);
    s_flush_go = CreateEventW(NULL, FALSE, FALSE, NULL);
    s_flush_done = CreateEventW(NULL, TRUE, FALSE, NULL);
    s_names_go = CreateEventW(NULL, FALSE, FALSE, NULL);
    s_names_done = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!s_names_go || !s_names_done)
        return;
    if (!s_go || !s_done || !s_flush_go || !s_flush_done)
        return;
    flush = CreateThread(NULL, 0, flush_thread, NULL, 0, NULL);
    s_writer = CreateThread(NULL, 0, writer_thread, NULL, 0, &s_writer_tid);
    if (!flush || !s_writer)
        return;                         /* no report; Windows' own handling stays */
    CloseHandle(flush);
    SetThreadPriority(s_writer, THREAD_PRIORITY_HIGHEST);
    who = CreateThread(NULL, 0, names_thread, NULL, 0, &s_names_tid);
    if (who) {
        SetThreadPriority(who, THREAD_PRIORITY_HIGHEST);
        CloseHandle(who);
    } else
        SetEvent(s_names_done);         /* reports without names */

    SetUnhandledExceptionFilter(crash_filter);
    SetThreadStackGuarantee(&guarantee);    /* room for the filter after a stack overflow */
    signal(SIGABRT, on_abort);
    _set_abort_behavior(0, _CALL_REPORTFAULT);
    _set_invalid_parameter_handler(on_invalid);
}

