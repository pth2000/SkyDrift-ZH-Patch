#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <tlhelp32.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include "zlib.h"
#include "tool.h"

#define PATH_COUNT 1024
#define ARCHIVE_LIMIT (96u * 1024u * 1024u)

typedef struct {
    const wchar_t *name;
    const char *beforeHash, *afterHash, *legacyHash;
    DWORD beforeSize, afterSize, offset, removed, inserted, payloadOffset, payloadSize;
} Patch;

#include "manifest.h"
#define PATCH_COUNT (sizeof(patches) / sizeof(patches[0]))

typedef struct { BYTE *data; DWORD size; } Bytes;
enum State { ORIGINAL, PATCHED, LEGACY };
enum Mode { INSTALL, RESTORE, STATUS, BUTTON_INSTALL, BUTTON_RESTORE };

typedef struct {
    wchar_t live[PATH_COUNT], backup[PATH_COUNT], stage[PATH_COUNT], rollback[PATH_COUNT];
    char liveHash[65];
    enum State state;
    BOOL changed;
} Entry;

typedef BOOL (WINAPI *AcquireContext)(DWORD *, LPCWSTR, LPCWSTR, DWORD, DWORD);
typedef BOOL (WINAPI *CreateHash)(DWORD, DWORD, DWORD, DWORD, DWORD *);
typedef BOOL (WINAPI *HashData)(DWORD, const BYTE *, DWORD, DWORD);
typedef BOOL (WINAPI *GetHashParam)(DWORD, DWORD, BYTE *, DWORD *, DWORD);
typedef BOOL (WINAPI *DestroyHash)(DWORD);
typedef BOOL (WINAPI *ReleaseContext)(DWORD, DWORD);

static Entry entries[PATCH_COUNT];
static HWND message_owner;
static const BYTE tach[] = {'T', 'A', 'C', 'H', 1, 0, 3, 0};
static const BYTE flushEnd[] = {0, 0, 255, 255};
static const wchar_t ui_title[] = L"SkyDrift 汉化工具";
static const wchar_t ui_folder[] = L"请把本程序放在 SkyDrift.exe 旁边，再双击运行。";
static const wchar_t ui_unknown[] = L"无法识别以下游戏资源。请确认游戏版本，并检查文件是否完整。";
static const wchar_t ui_backup[] = L"以下资源的原版备份缺失或校验失败。";
static const wchar_t ui_failed[] = L"操作未完成。请确认游戏已退出，且游戏目录可写。";
static const wchar_t ui_lock[] = L"目前无法写入游戏目录。请确认目录可写，且没有其他补丁操作正在运行。";
static const wchar_t ui_rollback[] = L"部分资源未能自动还原。原版备份位于 .skydrift-zh-original 文件夹。";
static const wchar_t ui_running[] = L"请先退出正在运行的 SkyDrift。";

static BOOL join_path(wchar_t *out, const wchar_t *base, const wchar_t *leaf)
{
    size_t length = wcslen(base);
    if (length + wcslen(leaf) + 2 > PATH_COUNT) return FALSE;
    wcscpy(out, base);
    if (length && base[length - 1] != L'\\') wcscat(out, L"\\");
    wcscat(out, leaf);
    return TRUE;
}

static BOOL game_path(wchar_t *path)
{
    wchar_t root[PATH_COUNT];
    DWORD length = GetModuleFileNameW(NULL, root, PATH_COUNT);
    if (!length || length >= PATH_COUNT) return FALSE;
    wchar_t *slash = wcsrchr(root, L'\\');
    if (!slash) return FALSE;
    slash[1] = 0;
    return join_path(path, root, L"SkyDrift.exe");
}

BOOL translation_game_running(void)
{
    wchar_t game[PATH_COUNT];
    if (!game_path(game)) return FALSE;
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) return FALSE;
    BOOL running = FALSE;
    PROCESSENTRY32W entry = {0};
    entry.dwSize = sizeof(entry);
    if (Process32FirstW(snapshot, &entry)) do {
        if (lstrcmpiW(entry.szExeFile, L"SkyDrift.exe")) continue;
        HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, entry.th32ProcessID);
        if (!process) continue;
        wchar_t image[PATH_COUNT];
        DWORD length = PATH_COUNT;
        running = QueryFullProcessImageNameW(process, 0, image, &length) && !lstrcmpiW(image, game);
        CloseHandle(process);
    } while (!running && Process32NextW(snapshot, &entry));
    CloseHandle(snapshot);
    return running;
}

static void trace(const char *message)
{
    DWORD written;
    HANDLE handle = GetStdHandle(STD_OUTPUT_HANDLE);
    if (handle && handle != INVALID_HANDLE_VALUE) WriteFile(handle, message, (DWORD) strlen(message), &written, NULL);
}

static void show_error(enum Mode mode, const wchar_t *message, const wchar_t *name)
{
    wchar_t buffer[PATH_COUNT];
    if (mode == STATUS) return;
    if (mode != BUTTON_INSTALL && mode != BUTTON_RESTORE) {
        trace("Patch operation could not complete");
        if (name) {
            char ascii[100];
            unsigned i;
            for (i = 0; name[i] && i + 1 < sizeof(ascii); i++) ascii[i] = (char) name[i];
            ascii[i] = 0;
            trace(": ");
            trace(ascii);
        }
        trace("\r\n");
        return;
    }
    wcscpy(buffer, message);
    if (name && wcslen(message) + wcslen(name) + 3 < PATH_COUNT) {
        wcscat(buffer, L"\n");
        wcscat(buffer, name);
    }
    MessageBoxW(message_owner, buffer, ui_title, MB_OK | MB_ICONERROR);
}

static BOOL sha256(const Bytes *bytes, char digest[65])
{
    static const char hex[] = "0123456789ABCDEF";
    BYTE sha[32];
    DWORD provider = 0, hash = 0, size = sizeof(sha);
    BOOL ok = FALSE;
    unsigned i;
    HMODULE dll = LoadLibraryW(L"advapi32.dll");
    if (!dll) return FALSE;
    AcquireContext acquire = (AcquireContext) GetProcAddress(dll, "CryptAcquireContextW");
    CreateHash create = (CreateHash) GetProcAddress(dll, "CryptCreateHash");
    HashData update = (HashData) GetProcAddress(dll, "CryptHashData");
    GetHashParam result = (GetHashParam) GetProcAddress(dll, "CryptGetHashParam");
    DestroyHash destroy = (DestroyHash) GetProcAddress(dll, "CryptDestroyHash");
    ReleaseContext release = (ReleaseContext) GetProcAddress(dll, "CryptReleaseContext");
    if (acquire && create && update && result && destroy && release &&
        acquire(&provider, NULL, NULL, 24u, 0xF0000000u) && create(provider, 0x800Cu, 0, 0, &hash) &&
        update(hash, bytes->data, bytes->size, 0) && result(hash, 2, sha, &size, 0) && size == sizeof(sha)) {
        for (i = 0; i < sizeof(sha); i++) {
            digest[i * 2] = hex[sha[i] >> 4];
            digest[i * 2 + 1] = hex[sha[i] & 15];
        }
        digest[64] = 0;
        ok = TRUE;
    }
    if (hash) destroy(hash);
    if (provider) release(provider, 0);
    FreeLibrary(dll);
    return ok;
}

static BOOL ordinary(const wchar_t *name, BOOL directory)
{
    DWORD attrs = GetFileAttributesW(name);
    return attrs != INVALID_FILE_ATTRIBUTES && !(attrs & FILE_ATTRIBUTE_REPARSE_POINT) &&
        (!!(attrs & FILE_ATTRIBUTE_DIRECTORY) == !!directory);
}

BOOL translation_game_present(void)
{
    wchar_t path[PATH_COUNT];
    return game_path(path) && ordinary(path, FALSE);
}

static BOOL read_bytes(const wchar_t *name, Bytes *bytes)
{
    DWORD size, read = 0;
    HANDLE file;
    BOOL ok = FALSE;
    memset(bytes, 0, sizeof(*bytes));
    if (!ordinary(name, FALSE)) return FALSE;
    file = CreateFileW(name, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE) return FALSE;
    size = GetFileSize(file, NULL);
    if (size && size <= ARCHIVE_LIMIT) {
        bytes->data = malloc(size);
        ok = bytes->data && ReadFile(file, bytes->data, size, &read, NULL) && read == size;
        bytes->size = ok ? size : 0;
    }
    CloseHandle(file);
    if (!ok) { free(bytes->data); bytes->data = NULL; }
    return ok;
}

static BOOL write_bytes(const wchar_t *name, const Bytes *bytes)
{
    DWORD written = 0;
    HANDLE file = CreateFileW(name, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE) return FALSE;
    BOOL ok = WriteFile(file, bytes->data, bytes->size, &written, NULL) && written == bytes->size && FlushFileBuffers(file);
    CloseHandle(file);
    if (!ok) DeleteFileW(name);
    return ok;
}

static BOOL file_hash(const wchar_t *name, char digest[65])
{
    Bytes bytes;
    if (!read_bytes(name, &bytes)) return FALSE;
    BOOL ok = sha256(&bytes, digest);
    free(bytes.data);
    return ok;
}

static BOOL inflate_archive(const Bytes *archive, DWORD limit, Bytes *raw)
{
    z_stream stream;
    int rc;
    memset(raw, 0, sizeof(*raw));
    if (archive->size < sizeof(tach) + sizeof(flushEnd) || memcmp(archive->data, tach, sizeof(tach))) return FALSE;
    memset(&stream, 0, sizeof(stream));
    if (inflateInit2(&stream, -15) != Z_OK) return FALSE;
    raw->data = malloc(limit + 1);
    if (!raw->data) { inflateEnd(&stream); return FALSE; }
    stream.next_in = archive->data + sizeof(tach);
    stream.avail_in = archive->size - sizeof(tach);
    stream.next_out = raw->data;
    stream.avail_out = limit + 1;
    rc = inflate(&stream, Z_SYNC_FLUSH);
    BOOL ok = (rc == Z_OK || rc == Z_STREAM_END || rc == Z_BUF_ERROR) && stream.avail_in == 0 && stream.total_out <= limit;
    raw->size = (DWORD) stream.total_out;
    inflateEnd(&stream);
    if (!ok) { free(raw->data); memset(raw, 0, sizeof(*raw)); }
    return ok;
}

static BOOL deflate_archive(const Bytes *raw, Bytes *archive)
{
    z_stream stream;
    memset(archive, 0, sizeof(*archive));
    memset(&stream, 0, sizeof(stream));
    if (deflateInit2(&stream, 6, Z_DEFLATED, -15, 8, Z_DEFAULT_STRATEGY) != Z_OK) return FALSE;
    DWORD bound = (DWORD) deflateBound(&stream, raw->size) + 32;
    archive->data = malloc(sizeof(tach) + bound);
    if (!archive->data) { deflateEnd(&stream); return FALSE; }
    memcpy(archive->data, tach, sizeof(tach));
    stream.next_in = raw->data;
    stream.avail_in = raw->size;
    stream.next_out = archive->data + sizeof(tach);
    stream.avail_out = bound;
    int rc = deflate(&stream, Z_SYNC_FLUSH);
    archive->size = (DWORD) stream.total_out + sizeof(tach);
    BOOL ok = rc == Z_OK && stream.avail_in == 0 && stream.avail_out && stream.total_out >= sizeof(flushEnd) &&
        !memcmp(archive->data + archive->size - sizeof(flushEnd), flushEnd, sizeof(flushEnd));
    deflateEnd(&stream);
    if (!ok) { free(archive->data); memset(archive, 0, sizeof(*archive)); }
    return ok;
}

static BOOL inspect(const Patch *patch, Entry *entry)
{
    Bytes bytes, raw;
    char rawHash[65];
    if (!read_bytes(entry->live, &bytes)) return FALSE;
    BOOL ok = sha256(&bytes, entry->liveHash);
    if (ok && !strcmp(entry->liveHash, patch->beforeHash)) entry->state = ORIGINAL;
    else if (ok && inflate_archive(&bytes, ARCHIVE_LIMIT, &raw)) {
        ok = sha256(&raw, rawHash);
        free(raw.data);
        if (ok && !strcmp(rawHash, patch->afterHash)) entry->state = PATCHED;
        else if (ok && !strcmp(rawHash, patch->legacyHash)) entry->state = LEGACY;
        else ok = FALSE;
    } else ok = FALSE;
    free(bytes.data);
    return ok;
}

static BOOL load_payload(const wchar_t *self, Bytes *payload)
{
    DWORD actual;
    HANDLE file = CreateFileW(self, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE) return FALSE;
    DWORD size = GetFileSize(file, NULL);
    payload->data = size > PAYLOAD_LENGTH && size < ARCHIVE_LIMIT ? malloc(PAYLOAD_LENGTH) : NULL;
    BOOL ok = payload->data && SetFilePointer(file, (LONG) (size - PAYLOAD_LENGTH), NULL, FILE_BEGIN) != INVALID_SET_FILE_POINTER &&
        ReadFile(file, payload->data, PAYLOAD_LENGTH, &actual, NULL) && actual == PAYLOAD_LENGTH;
    CloseHandle(file);
    payload->size = ok ? PAYLOAD_LENGTH : 0;
    if (!ok) { free(payload->data); payload->data = NULL; }
    return ok;
}

static BOOL stage_patch(const Patch *patch, const Entry *entry, const Bytes *payload)
{
    Bytes original = {0}, raw = {0}, updated = {0}, archive = {0};
    char hash[65];
    BOOL ok = FALSE;
    if (!read_bytes(entry->backup, &original) || !sha256(&original, hash) || strcmp(hash, patch->beforeHash) ||
        !inflate_archive(&original, patch->beforeSize, &raw) || raw.size != patch->beforeSize ||
        patch->offset + patch->removed > raw.size || patch->offset + patch->inserted > patch->afterSize ||
        patch->payloadOffset + patch->payloadSize > payload->size) goto cleanup;
    updated.size = patch->afterSize;
    updated.data = malloc(updated.size);
    if (!updated.data) goto cleanup;
    memcpy(updated.data, raw.data, patch->offset);
    uLongf inserted = patch->inserted;
    if (uncompress(updated.data + patch->offset, &inserted, payload->data + patch->payloadOffset, patch->payloadSize) != Z_OK ||
        inserted != patch->inserted) goto cleanup;
    DWORD tail = raw.size - patch->offset - patch->removed;
    if (tail != updated.size - patch->offset - patch->inserted) goto cleanup;
    memcpy(updated.data + patch->offset + patch->inserted, raw.data + patch->offset + patch->removed, tail);
    ok = sha256(&updated, hash) && !strcmp(hash, patch->afterHash) && deflate_archive(&updated, &archive) && write_bytes(entry->stage, &archive);

cleanup:
    free(original.data);
    free(raw.data);
    free(updated.data);
    free(archive.data);
    return ok;
}

static BOOL save_original(const Patch *patch, const Entry *entry)
{
    char hash[65];
    if (GetFileAttributesW(entry->backup) == INVALID_FILE_ATTRIBUTES) {
        if (entry->state != ORIGINAL || !CopyFileW(entry->live, entry->backup, TRUE)) return FALSE;
    }
    return file_hash(entry->backup, hash) && !strcmp(hash, patch->beforeHash);
}

static BOOL write_game(enum Mode mode, BOOL restore, const wchar_t *self, const wchar_t *root, const wchar_t *backup)
{
    static wchar_t lockPath[PATH_COUNT], work[PATH_COUNT];
    wchar_t workName[60];
    const wchar_t *errorName = NULL, *error = ui_failed;
    BOOL ok = FALSE, rollbackError = FALSE;
    Bytes payload = {0};
    unsigned i;
    char hash[65];
    wsprintfW(workName, L".skydrift-zh-stage-%08lX-%08lX", GetCurrentProcessId(), GetTickCount());
    if (!join_path(lockPath, root, L".skydrift-zh-v2-lock") || !join_path(work, root, workName)) return FALSE;
    HANDLE lock = CreateFileW(lockPath, GENERIC_WRITE | DELETE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, NULL);
    if (lock == INVALID_HANDLE_VALUE) { show_error(mode, ui_lock, NULL); return FALSE; }
    if (!CreateDirectoryW(work, NULL)) goto cleanup;
    if (!restore && !CreateDirectoryW(backup, NULL) && !ordinary(backup, TRUE)) goto cleanup;
    if (!restore && !load_payload(self, &payload)) goto cleanup;

    for (i = 0; i < PATCH_COUNT; i++) {
        const Patch *patch = &patches[i];
        Entry *entry = &entries[i];
        if (entry->state == (restore ? ORIGINAL : PATCHED)) continue;
        errorName = patch->name;
        error = ui_backup;
        if (!save_original(patch, entry)) goto cleanup;
        error = ui_failed;
        wchar_t staged[100], rollback[100];
        wcscpy(staged, L"next-");
        wcscat(staged, patch->name);
        wcscpy(rollback, L"previous-");
        wcscat(rollback, patch->name);
        if (!join_path(entry->stage, work, staged) || !join_path(entry->rollback, work, rollback)) goto cleanup;
        if (restore ? !CopyFileW(entry->backup, entry->stage, TRUE) : !stage_patch(patch, entry, &payload)) goto cleanup;
        if (!CopyFileW(entry->live, entry->rollback, TRUE) || !file_hash(entry->rollback, hash) || strcmp(hash, entry->liveHash)) goto cleanup;
    }
    for (i = 0; i < PATCH_COUNT; i++) {
        Entry *entry = &entries[i];
        if (!entry->stage[0]) continue;
        errorName = patches[i].name;
        if (!file_hash(entry->live, hash) || strcmp(hash, entry->liveHash) ||
            !MoveFileExW(entry->stage, entry->live, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) goto cleanup;
        entry->changed = TRUE;
    }
    ok = TRUE;

cleanup:
    for (i = 0; i < PATCH_COUNT; i++) {
        Entry *entry = &entries[i];
        if (!ok && entry->changed && !MoveFileExW(entry->rollback, entry->live, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
            rollbackError = TRUE;
        } else if (entry->rollback[0]) DeleteFileW(entry->rollback);
        if (entry->stage[0]) DeleteFileW(entry->stage);
    }
    if (!rollbackError) RemoveDirectoryW(work);
    CloseHandle(lock);
    free(payload.data);
    if (!ok) show_error(mode, rollbackError ? ui_rollback : error, errorName);
    return ok;
}

static int run_patch(enum Mode mode)
{
    static wchar_t self[PATH_COUNT], root[PATH_COUNT], game[PATH_COUNT], exports[PATH_COUNT], backup[PATH_COUNT];
    unsigned i, installed = 0, original = 0;
    BOOL restore;
    memset(entries, 0, sizeof(entries));
    DWORD length = GetModuleFileNameW(NULL, self, PATH_COUNT);
    if (!length || length >= PATH_COUNT) return 2;
    wcscpy(root, self);
    wchar_t *slash = wcsrchr(root, L'\\');
    if (!slash) return 2;
    slash[1] = 0;
    if (!join_path(game, root, L"SkyDrift.exe") || !ordinary(game, FALSE) ||
        !join_path(exports, root, L"exports") || !ordinary(exports, TRUE) ||
        !join_path(backup, root, L".skydrift-zh-original") ||
        (GetFileAttributesW(backup) != INVALID_FILE_ATTRIBUTES && !ordinary(backup, TRUE))) {
        show_error(mode, ui_folder, NULL);
        return 2;
    }
    for (i = 0; i < PATCH_COUNT; i++) {
        Entry *entry = &entries[i];
        const Patch *patch = &patches[i];
        if (!join_path(entry->live, exports, patch->name) || !join_path(entry->backup, backup, patch->name) || !inspect(patch, entry)) {
            show_error(mode, ui_unknown, patch->name);
            return 3;
        }
        installed += entry->state == PATCHED;
        original += entry->state == ORIGINAL;
    }
    if (mode == STATUS) {
        return installed == PATCH_COUNT ? 0 : original == PATCH_COUNT ? 10 : 11;
    }
    restore = mode == RESTORE || mode == BUTTON_RESTORE;
    if (!restore && installed == PATCH_COUNT) return 0;
    if (restore && original == PATCH_COUNT) return 0;
    if (translation_game_running()) {
        show_error(mode, ui_running, NULL);
        return 4;
    }
    if (!write_game(mode, restore, self, root, backup)) return 4;
    return 0;
}

int translation_state(void)
{
    int state = run_patch(STATUS);
    if (state == 0 || state == 11) return TRANSLATION_INSTALLED;
    if (state == TRANSLATION_ORIGINAL) return TRANSLATION_ORIGINAL;
    return TRANSLATION_UNKNOWN;
}

int translation_command(const wchar_t *arguments)
{
    if (!wcscmp(arguments, L"--install")) return run_patch(INSTALL);
    if (!wcscmp(arguments, L"--restore")) return run_patch(RESTORE);
    if (!wcscmp(arguments, L"--status")) return run_patch(STATUS);
    return -1;
}

BOOL translation_change(HWND owner, BOOL restore)
{
    message_owner = owner;
    int result = run_patch(restore ? BUTTON_RESTORE : BUTTON_INSTALL);
    message_owner = NULL;
    return result == 0;
}

