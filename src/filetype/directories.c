#include <stddef.h>
#include "filetype/types.h"
#include "util/debug.h"

typedef struct {
    StringView prefix;
    StringView suffix;
    FileTypeEnum filetype;
} DirPrefixMap;

static const DirPrefixMap etc_subdirs[] = {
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

static const DirPrefixMap run_subdirs[] = {
    {SV("tmpfiles.d/"), SV(".conf"), TMPFILES},
    {SV("udev/rules.d/"), SV(".rules"), UDEV},
};

static const DirPrefixMap usr_lib_subdirs[] = {
    {SV("tmpfiles.d/"), SV(".conf"), TMPFILES},
    {SV("udev/rules.d/"), SV(".rules"), UDEV},
};

static const DirPrefixMap usr_share_subdirs[] = {
    {SV("user-tmpfiles.d/"), SV(".conf"), TMPFILES},
    {SV("xkeyboard-config-2/rules/"), SV(""), XKB_RULES},
    {SV("xkeyboard-config-2/"), SV(""), XKB},
    {SV(""), SV(".conf"), CONFIG},
};

static const DirPrefixMap home_subdirs[] = {
    {SV(".config/audacity/"), SV(".cfg"), INI},
    {SV(".config/firejail/"), SV(".profile"), CONFIG},
    {SV(".config/kanshi/"), SV(""), CONFIG},
    {SV(".config/pipewire/"), SV(".conf"), SPA_JSON},
    {SV(".config/sway/"), SV(""), CONFIG},
    {SV(".config/user-tmpfiles.d/"), SV(".conf"), TMPFILES},
    {SV(".config/weechat/"), SV(".conf"), INI},
    {SV(".config/wireplumber/"), SV(".conf"), SPA_JSON},
    {SV(".config/xkb/rules/"), SV(""), XKB_RULES},
    {SV(".config/xkb/"), SV(""), XKB},
    {SV(".gnupg/"), SV(".conf"), CONFIG},
    {SV(".local/share/user-tmpfiles.d/"), SV(".conf"), TMPFILES},
};

typedef struct {
    StringView prefix;
    const DirPrefixMap *map;
    size_t maplen;
} TopLevelDirPrefixMap;

static const TopLevelDirPrefixMap top_level_dirs[] = {
    {SV("/etc/"), etc_subdirs, ARRAYLEN(etc_subdirs)},
    {SV("/run/"), run_subdirs, ARRAYLEN(run_subdirs)},
    {SV("/usr/lib/"), usr_lib_subdirs, ARRAYLEN(usr_lib_subdirs)},
    {SV("/usr/local/lib/"), usr_lib_subdirs, ARRAYLEN(usr_lib_subdirs)},
    {SV("/usr/share/"), usr_share_subdirs, ARRAYLEN(usr_share_subdirs)},
    {SV("/usr/local/share/"), usr_share_subdirs, ARRAYLEN(usr_share_subdirs)},
};

static const StringView top_level_home_dirs[] = {
    SV("/home/"),
    SV("/Users/"),
    SV("/var/home/"),
};

static FileTypeEnum dirmap_lookup (
    StringView path,
    const DirPrefixMap *map,
    size_t maplen
) {
    for (size_t i = 0; i < maplen; i++) {
        const DirPrefixMap *p = &map[i];
        if (strview_has_sv_prefix_and_suffix(path, p->prefix, p->suffix)) {
            return p->filetype;
        }
    }

    return NONE;
}

// Returns `path` with the home path prefix (e.g. /home/xyz/) removed,
// or a zero-length StringView if `path` has no such prefix
static StringView get_home_relative_path(StringView path)
{
    for (size_t i = 0; i < ARRAYLEN(top_level_home_dirs); i++) {
        if (!strview_remove_matching_sv_prefix(&path, top_level_home_dirs[i])) {
            continue;
        }

        // Require a non-empty username component followed by '/'
        ssize_t slash = strview_memchr_idx(path, '/');
        if (slash <= 0) {
            break;
        }

        strview_remove_prefix(&path, slash + 1);
        return path;
    }

    return strview(NULL);
}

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

    for (size_t i = 0; i < ARRAYLEN(home_subdirs); i++) {
        const DirPrefixMap *p = &home_subdirs[i];
        BUG_ON(p->prefix.length == 0);
        BUG_ON(!strview_has_suffix(p->prefix, "/"));
        BUG_ON(p->suffix.length && !strview_has_prefix(p->suffix, "."));
        BUG_ON(p->filetype >= NR_BUILTIN_FILETYPES);
    }
}

FileTypeEnum filetype_from_path(StringView path)
{
    if (path.length < STRLEN("/etc/_")) {
        return NONE;
    }

    StringView rel = get_home_relative_path(path);
    if (rel.length) {
        FileTypeEnum ft = dirmap_lookup(rel, home_subdirs, ARRAYLEN(home_subdirs));
        if (ft != NONE) {
            return ft;
        }
    }

    for (size_t i = 0; i < ARRAYLEN(top_level_dirs); i++) {
        const TopLevelDirPrefixMap *tld = &top_level_dirs[i];
        if (!strview_remove_matching_sv_prefix(&path, tld->prefix)) {
            continue;
        }

        return dirmap_lookup(path, tld->map, tld->maplen);
    }

    return NONE;
}
