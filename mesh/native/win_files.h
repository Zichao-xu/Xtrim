// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only
#include <aclapi.h>
#include <sddl.h>
#define enter_home() chdir(home)
#define make_directory(p) win_private_dir(p, 0)
#define replace_record(p, name) MoveFileExA(p, name, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)

int win_absolute(const char *p) {
    return *p == '/' || *p == '\\' || (*p && p[1] == ':' && (p[2] == '/' || p[2] == '\\'));
}
// Only the current principal, Administrators and SYSTEM may access secrets. New directories grant
// SYSTEM and Administrators only, so an elevated administrator and the service share them (D017).
static PSID principal(void) {
    static union { TOKEN_USER user; BYTE storage[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE]; } info;
    HANDLE token;
    DWORD size;
    CHECK(OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token), "cannot identify user");
    BOOL ok = GetTokenInformation(token, TokenUser, &info, sizeof info, &size);
    CloseHandle(token);
    CHECK(ok, "cannot read user SID");
    return info.user.User.Sid;
}
static int trusted(PSID sid) {
    return EqualSid(sid, principal()) || IsWellKnownSid(sid, WinLocalSystemSid) ||
           IsWellKnownSid(sid, WinBuiltinAdministratorsSid);
}
static int private_acl(HANDLE h) {
    PACL acl;
    PSID owner;
    PSECURITY_DESCRIPTOR sd;
    if (GetSecurityInfo(h, SE_FILE_OBJECT, OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION,
                        &owner, NULL, &acl, NULL, &sd)) return 0;
    int ok = acl && owner && trusted(owner);
    for (DWORD i = 0; ok && i < acl->AceCount; i++) {
        ACCESS_ALLOWED_ACE *ace;
        ok = GetAce(acl, i, (void **)&ace) &&
             ace->Header.AceType == ACCESS_ALLOWED_ACE_TYPE && trusted(&ace->SidStart);
    }
    LocalFree(sd);
    return ok;
}
int win_private_dir(const char *path, int reuse) {
    SECURITY_ATTRIBUTES sa = {.nLength = sizeof sa};
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorA("D:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)", SDDL_REVISION_1,
                                                              &sa.lpSecurityDescriptor, NULL)) return -1;
    int ok = CreateDirectoryA(path, &sa) || (reuse && GetLastError() == ERROR_ALREADY_EXISTS);
    LocalFree(sa.lpSecurityDescriptor);
    if (!ok) return -1;
    HANDLE h = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING,
                           FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    BY_HANDLE_FILE_INFORMATION info;
    ok = GetFileInformationByHandle(h, &info) && (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) &&
         !(info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) && private_acl(h);
    if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
    return ok ? 0 : -1;
}
int win_input(const char *path, int secret) {
    HANDLE h = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                           FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (h == INVALID_HANDLE_VALUE) return -1;
    BY_HANDLE_FILE_INFORMATION info;
    if (GetFileType(h) == FILE_TYPE_DISK && GetFileInformationByHandle(h, &info) &&
        !(info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)) &&
        (!secret || private_acl(h))) {
        int fd = _open_osfhandle((intptr_t)h, _O_RDONLY | _O_BINARY);
        if (fd >= 0) return fd;
    }
    CloseHandle(h);
    return -1;
}
int win_lock(const char *home, int card) {
    char path[PATH_MAX];
    if (snprintf(path, sizeof path, "%s/node.pq", home) >= PATH_MAX) return 0;
    if (card && !access(path, 0)) return 1;
    snprintf(path, sizeof path, "%s/lock", home);
    // A non-inherited exclusive handle lives until process exit.
    return CreateFileA(path, GENERIC_WRITE, 0, NULL, OPEN_ALWAYS, FILE_FLAG_OPEN_REPARSE_POINT, NULL) != INVALID_HANDLE_VALUE;
}
