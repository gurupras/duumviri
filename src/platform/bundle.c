#include "bundle.h"

#include "core/dir.h"
#include "core/file.h"
#include "core/log.h"
#include "zip/zip.h"

#include <shlobj.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

// Layout under %LOCALAPPDATA%\Duumviri\data\<id>: manifest.txt, "complete" and the packed files.
// The manifest lists every file as "<sha256> <size> <path>". It is written first and "complete"
// last, so an interrupted unpacking is done again, and only listed files are ever removed.

#define ID_LENGTH 16
#define MANIFEST_NAME "manifest.txt"
#define MARKER_NAME "complete"
#define PATH_SIZE 1024

static char assets_directory[FILE_NAME_MAX];

typedef struct {
    wchar_t path[PATH_SIZE];
} wide_path;

static const void *load_resource(const wchar_t *name, size_t *size)
{
    HRSRC resource = FindResourceW(NULL, name, MAKEINTRESOURCEW(10)); // RT_RCDATA
    if (!resource) {
        return 0;
    }
    HGLOBAL handle = LoadResource(NULL, resource);
    *size = SizeofResource(NULL, resource);
    return handle ? LockResource(handle) : 0;
}

// directory/name, or directory alone when name is null; name is UTF-8 with forward slashes
static int join(wide_path *result, const wchar_t *directory, const char *name)
{
    int length = (int) wcslen(directory);
    if (length >= PATH_SIZE - 2) {
        return 0;
    }
    wcscpy(result->path, directory);
    if (!name) {
        return 1;
    }
    result->path[length++] = L'\\';
    if (!MultiByteToWideChar(CP_UTF8, 0, name, -1, result->path + length, PATH_SIZE - length)) {
        return 0;
    }
    for (wchar_t *c = result->path + length; *c; c++) {
        if (*c == L'/') {
            *c = L'\\';
        }
    }
    return 1;
}

static void create_parents(wchar_t *path, size_t skip)
{
    for (wchar_t *c = path + skip + 1; *c; c++) {
        if (*c == L'\\') {
            *c = 0;
            CreateDirectoryW(path, NULL);
            *c = L'\\';
        }
    }
}

static int write_file(const wchar_t *path, const void *contents, size_t size)
{
    HANDLE file = CreateFileW(path, GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE) {
        return 0;
    }
    DWORD written = 0;
    int result = WriteFile(file, contents, (DWORD) size, &written, NULL) && written == size;
    return CloseHandle(file) && result;
}

// the contents with a 0 after them, to be freed by the caller
static char *read_text(const wchar_t *path)
{
    HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE) {
        return 0;
    }
    DWORD size = GetFileSize(file, NULL);
    DWORD length = 0;
    char *text = size < 16 * 1024 * 1024 ? malloc(size + 1) : 0;
    if (text && ReadFile(file, text, size, &length, NULL) && length == size) {
        text[size] = 0;
    } else {
        free(text);
        text = 0;
    }
    CloseHandle(file);
    return text;
}

// walks the lines of a manifest; returns where the next one starts, or 0 when there are no more
static const char *next_entry(const char *line, char *name, unsigned long long *size)
{
    while (*line) {
        const char *end = line + strcspn(line, "\r\n");
        const char *size_start = memchr(line, ' ', end - line);
        const char *next = end + strspn(end, "\r\n");
        if (size_start) {
            char *name_start;
            *size = strtoull(size_start + 1, &name_start, 10);
            if (*name_start == ' ' && name_start + 1 < end && end - name_start - 1 < PATH_SIZE) {
                snprintf(name, PATH_SIZE, "%.*s", (int) (end - name_start - 1), name_start + 1);
                return next;
            }
        }
        line = next;
    }
    return 0;
}

static int is_complete(const wchar_t *version, const char *manifest)
{
    wide_path path;
    if (!join(&path, version, MARKER_NAME) || GetFileAttributesW(path.path) == INVALID_FILE_ATTRIBUTES) {
        return 0;
    }
    char name[PATH_SIZE];
    unsigned long long size;
    for (const char *line = manifest; (line = next_entry(line, name, &size)) != 0;) {
        WIN32_FILE_ATTRIBUTE_DATA info;
        if (!join(&path, version, name) || !GetFileAttributesExW(path.path, GetFileExInfoStandard, &info) ||
            (((unsigned long long) info.nFileSizeHigh << 32) | info.nFileSizeLow) != size) {
            return 0;
        }
    }
    return 1;
}

static int unpack(struct zip_t *zip, const wchar_t *version, const char *manifest, size_t manifest_size)
{
    wide_path path;
    if (!join(&path, version, MARKER_NAME)) {
        return 0;
    }
    CreateDirectoryW(version, NULL);
    DeleteFileW(path.path);
    if (!join(&path, version, MANIFEST_NAME) || !write_file(path.path, manifest, manifest_size)) {
        return 0;
    }
    ssize_t total = zip_entries_total(zip);
    for (ssize_t i = 0; i < total; i++) {
        if (zip_entry_openbyindex(zip, i) != 0) {
            return 0;
        }
        const char *name = zip_entry_name(zip);
        int result = 1;
        if (!zip_entry_isdir(zip) && strcmp(name, MANIFEST_NAME) != 0) {
            size_t size = (size_t) zip_entry_size(zip);
            void *contents = malloc(size ? size : 1);
            result = contents && join(&path, version, name) &&
                (!size || zip_entry_noallocread(zip, contents, size) == (ssize_t) size);
            if (result) {
                create_parents(path.path, wcslen(version));
                result = write_file(path.path, contents, size);
            }
            if (!result) {
                log_error("Unable to unpack", name, 0);
            }
            free(contents);
        }
        zip_entry_close(zip);
        if (!result) {
            return 0;
        }
    }
    return join(&path, version, MARKER_NAME) && write_file(path.path, "", 0) && is_complete(version, manifest);
}

// removes what the manifest lists and nothing else: a folder holding anything more stays
static void remove_version(const wchar_t *version)
{
    wide_path path;
    if (join(&path, version, MARKER_NAME)) {
        DeleteFileW(path.path);
    }
    if (!join(&path, version, MANIFEST_NAME)) {
        return;
    }
    char *manifest = read_text(path.path);
    if (manifest) {
        char name[PATH_SIZE];
        unsigned long long size;
        size_t root = wcslen(version);
        int all_removed = 1;
        for (const char *line = manifest; (line = next_entry(line, name, &size)) != 0;) {
            if (strstr(name, "..") || !join(&path, version, name)) {
                continue;
            }
            if (!DeleteFileW(path.path)) {
                DWORD error = GetLastError();
                if (error != ERROR_FILE_NOT_FOUND && error != ERROR_PATH_NOT_FOUND) {
                    all_removed = 0;
                }
            }
            wchar_t *slash;
            while ((slash = wcsrchr(path.path, L'\\')) != 0 && (size_t) (slash - path.path) > root) {
                *slash = 0;
                if (!RemoveDirectoryW(path.path)) {
                    break;
                }
            }
        }
        free(manifest);
        if (all_removed && join(&path, version, MANIFEST_NAME)) {
            DeleteFileW(path.path); // kept otherwise, to try again next time
        }
    }
    RemoveDirectoryW(version);
}

static int is_version_name(const wchar_t *name)
{
    return wcslen(name) == ID_LENGTH && wcsspn(name, L"0123456789abcdef") == ID_LENGTH;
}

// keeps the current version and, of the others, the complete one used last
static void remove_old_versions(const wchar_t *data, const wchar_t *current)
{
    wide_path pattern;
    if (!join(&pattern, data, "*")) {
        return;
    }
    wide_path kept = { { 0 } };
    FILETIME kept_time = { 0 };
    // first pass finds the one to keep, the second removes the rest
    for (int removing = 0; removing < 2; removing++) {
        WIN32_FIND_DATAW found;
        HANDLE search = FindFirstFileW(pattern.path, &found);
        if (search == INVALID_HANDLE_VALUE) {
            return;
        }
        do {
            if (!(found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ||
                (found.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) ||
                !is_version_name(found.cFileName) || wcscmp(found.cFileName, current) == 0) {
                continue;
            }
            wide_path version;
            wide_path marker;
            if (_snwprintf(version.path, PATH_SIZE, L"%ls\\%ls", data, found.cFileName) < 0 ||
                !join(&marker, version.path, MARKER_NAME)) {
                continue;
            }
            if (!removing) {
                WIN32_FILE_ATTRIBUTE_DATA info;
                if (GetFileAttributesExW(marker.path, GetFileExInfoStandard, &info) &&
                    CompareFileTime(&info.ftLastWriteTime, &kept_time) > 0) {
                    kept_time = info.ftLastWriteTime;
                    kept = version;
                }
            } else if (wcscmp(version.path, kept.path) != 0) {
                remove_version(version.path);
            }
        } while (FindNextFileW(search, &found));
        FindClose(search);
    }
}

static int find_data_directory(wide_path *data)
{
    wchar_t local[MAX_PATH];
    if (FAILED(SHGetFolderPathW(NULL, CSIDL_LOCAL_APPDATA | CSIDL_FLAG_CREATE, NULL, 0, local))) {
        return 0;
    }
    wide_path base;
    if (!join(&base, local, "Duumviri") || !join(data, base.path, "data")) {
        return 0;
    }
    CreateDirectoryW(base.path, NULL);
    CreateDirectoryW(data->path, NULL);
    return 1;
}

static int prepare(struct zip_t *zip, const char *id)
{
    wide_path data;
    wide_path version;
    if (!find_data_directory(&data) || !join(&version, data.path, id)) {
        log_error("Unable to find a folder to unpack the game's files into", 0, 0);
        return 0;
    }
    void *manifest = 0;
    size_t manifest_size = 0;
    if (zip_entry_open(zip, MANIFEST_NAME) != 0) {
        return 0;
    }
    ssize_t read = zip_entry_read(zip, &manifest, &manifest_size);
    zip_entry_close(zip);
    char *text = read >= 0 ? malloc(manifest_size + 1) : 0;
    if (text) {
        memcpy(text, manifest, manifest_size);
        text[manifest_size] = 0;
    }
    free(manifest);
    if (!text) {
        return 0;
    }

    int result = is_complete(version.path, text);
    if (result) {
        // written again so that its time says when this version was last used
        wide_path marker;
        if (join(&marker, version.path, MARKER_NAME)) {
            write_file(marker.path, "", 0);
        }
    } else {
        log_info("Unpacking the game's files, version", id, 0);
        result = unpack(zip, version.path, text, manifest_size);
    }
    free(text);
    if (!result) {
        return 0;
    }

    wchar_t current[ID_LENGTH + 1] = { 0 };
    MultiByteToWideChar(CP_UTF8, 0, id, -1, current, ID_LENGTH + 1);
    remove_old_versions(data.path, current);

    wide_path assets;
    if (!join(&assets, version.path, ASSETS_DIR_NAME) ||
        !WideCharToMultiByte(CP_UTF8, 0, assets.path, -1, assets_directory, FILE_NAME_MAX, NULL, NULL)) {
        log_error("The path of the unpacked files is too long", 0, 0);
        assets_directory[0] = 0;
        return 0;
    }
    for (char *c = assets_directory; *c; c++) {
        if (*c == '\\') {
            *c = '/';
        }
    }
    log_info("Using the unpacked files at", assets_directory, 0);
    return 1;
}

int platform_bundle_prepare(void)
{
    size_t id_size = 0;
    size_t zip_size = 0;
    const void *id_data = load_resource(L"DUUMVIRI_BUNDLE_ID", &id_size);
    const void *zip_data = load_resource(L"DUUMVIRI_BUNDLE_ZIP", &zip_size);
    if (!id_data || id_size != ID_LENGTH || !zip_data) {
        log_error("The files that belong inside this program are missing", 0, 0);
        return 0;
    }
    char id[ID_LENGTH + 1] = { 0 };
    memcpy(id, id_data, ID_LENGTH);
    struct zip_t *zip = zip_stream_open(zip_data, zip_size, 0, 'r');
    if (!zip) {
        log_error("Unable to read the files inside this program", 0, 0);
        return 0;
    }
    // only one copy of the game at a time unpacks or removes
    HANDLE mutex = CreateMutexW(NULL, FALSE, L"Local\\DuumviriUnpack");
    if (mutex) {
        WaitForSingleObject(mutex, INFINITE);
    }
    int result = prepare(zip, id);
    if (mutex) {
        ReleaseMutex(mutex);
        CloseHandle(mutex);
    }
    zip_stream_close(zip);
    return result;
}

const char *platform_bundle_assets_directory(void)
{
    return assets_directory;
}
