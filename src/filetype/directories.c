#include <stddef.h>
#include "filetype/types.h"
#include "util/debug.h"

typedef struct {
    StringView prefix;
    StringView suffix;
    FileTypeEnum filetype;
} DirPrefixMap;

static const DirPrefixMap etc_dirs[] = {
    {SV("default/"), SV(""), SH},
    {SV("firejail/"), SV(""), CONFIG},
    {SV("nginx/"), SV(""), NGINX},
    {SV("pam.d/"), SV(""), CONFIG},
    {SV("sudoers.d/"), SV(""), CONFIG},
    {SV("systemd/"), SV(".conf"), INI},
    {SV("tmpfiles.d/"), SV(".conf"), TMPFILES},
    {SV("udev/rules.d/"), SV(".rules"), UDEV},
    {SV(""), SV(".conf"), CONFIG},
};

static const DirPrefixMap run_dirs[] = {
    {SV("tmpfiles.d/"), SV(".conf"), TMPFILES},
    {SV("udev/rules.d/"), SV(".rules"), UDEV},
};

static const DirPrefixMap usr_lib_dirs[] = {
    {SV("tmpfiles.d/"), SV(".conf"), TMPFILES},
    {SV("udev/rules.d/"), SV(".rules"), UDEV},
};

static const DirPrefixMap usr_share_dirs[] = {
    {SV("user-tmpfiles.d/"), SV(".conf"), TMPFILES},
    {SV("xkeyboard-config-2/rules/"), SV(""), XKB_RULES},
    {SV("xkeyboard-config-2/"), SV(""), XKB},
    {SV(""), SV(".conf"), CONFIG},
};

typedef struct {
    StringView prefix;
    const DirPrefixMap *map;
    size_t maplen;
} TopLevelDirPrefixMap;

static const TopLevelDirPrefixMap top_level_dirs[] = {
    {SV("/etc/"), etc_dirs, ARRAYLEN(etc_dirs)},
    {SV("/run/"), run_dirs, ARRAYLEN(run_dirs)},
    {SV("/usr/lib/"), usr_lib_dirs, ARRAYLEN(usr_lib_dirs)},
    {SV("/usr/local/lib/"), usr_lib_dirs, ARRAYLEN(usr_lib_dirs)},
    {SV("/usr/share/"), usr_share_dirs, ARRAYLEN(usr_share_dirs)},
    {SV("/usr/local/share/"), usr_share_dirs, ARRAYLEN(usr_share_dirs)},
};

UNITTEST {
    for (size_t i = 0; i < ARRAYLEN(top_level_dirs); i++) {
        const TopLevelDirPrefixMap *tld = &top_level_dirs[i];
        BUG_ON(tld->prefix.length < STRLEN("/etc/"));
        BUG_ON(!strview_has_prefix_and_suffix(tld->prefix, "/", "/"));

        for (size_t j = 0; j < tld->maplen; j++) {
            const DirPrefixMap *p = &tld->map[j];
            BUG_ON(p->prefix.length + p->suffix.length == 0);
            BUG_ON(p->prefix.length && !strview_has_suffix(p->prefix, "/"));
            BUG_ON(p->suffix.length && !strview_has_prefix(p->suffix, "."));
            BUG_ON(p->filetype >= NR_BUILTIN_FILETYPES);
        }
    }
}

FileTypeEnum filetype_from_path(StringView path)
{
    if (path.length < STRLEN("/etc/_")) {
        return NONE;
    }

    for (size_t i = 0; i < ARRAYLEN(top_level_dirs); i++) {
        const TopLevelDirPrefixMap *tld = &top_level_dirs[i];
        if (!strview_remove_matching_sv_prefix(&path, tld->prefix)) {
            continue;
        }

        for (size_t j = 0; j < tld->maplen; j++) {
            const DirPrefixMap *p = &tld->map[j];
            if (strview_has_sv_prefix_and_suffix(path, p->prefix, p->suffix)) {
                return p->filetype;
            }
        }

        break;
    }

    return NONE;
}
