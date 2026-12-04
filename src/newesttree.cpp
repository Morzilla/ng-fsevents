// SPDX-License-Identifier: LGPL-2.1-or-later
#include "newesttree.h"

#include <QDataStream>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSaveFile>

#include <algorithm>
#include <fcntl.h>
#include <pwd.h>
#include <sys/stat.h>
#include <unistd.h>

namespace
{
uint uidMin()
{
    QFile defs(QStringLiteral("/etc/login.defs"));
    if (defs.open(QIODevice::ReadOnly)) {
        static const QRegularExpression line(QStringLiteral("^\\s*UID_MIN\\s+(\\d+)"));
        while (!defs.atEnd()) {
            const auto match = line.match(QString::fromUtf8(defs.readLine()));
            if (match.hasMatch()) {
                return match.captured(1).toUInt();
            }
        }
    }
    return 1000;
}

bool isUnder(const QString &path, const QString &root)
{
    return path == root || (path.startsWith(root) && path.at(root.size()) == QLatin1Char('/'));
}

constexpr quint32 s_magic = 0x4e474632; // "NGF2": the map of the folders, then when events were last lost
}

QList<NewestTree::Home> NewestTree::userHomes()
{
    QList<Home> homes;
    const uint minimum = uidMin();
    setpwent();
    while (passwd *entry = getpwent()) {
        if (entry->pw_uid < minimum || entry->pw_uid == 65534 || !entry->pw_dir || entry->pw_dir[0] != '/') {
            continue; // system accounts and nobody
        }
        QString path = QFile::decodeName(entry->pw_dir);
        while (path.size() > 1 && path.endsWith(QLatin1Char('/'))) {
            path.chop(1);
        }
        // the kernel reports where a folder really is: a home that is a link is known by both names
        const QString real = QFileInfo(path).canonicalFilePath();
        homes.append({entry->pw_uid, path, real.isEmpty() ? path : real, {}, {}, {}, {}, {}, {}, {}, {}});
    }
    endpwent();
    return homes;
}

NewestTree::NewestTree(const QList<Home> &homes)
    : m_homes(homes)
{
}

const NewestTree::Home *NewestTree::homeFor(const QString &real) const
{
    const Home *best = nullptr;
    for (const Home &home : m_homes) {
        if (isUnder(real, home.real) && (!best || home.real.size() > best->real.size())) {
            best = &home;
        }
    }
    return best;
}

const NewestTree::Home *NewestTree::homeOf(uint uid) const
{
    for (const Home &home : m_homes) {
        if (home.uid == uid) {
            return &home;
        }
    }
    return nullptr;
}

bool NewestTree::hasHome(uint uid) const
{
    return homeOf(uid) != nullptr;
}

namespace
{
QByteArray readExclusions(const QString &file, bool ownedBy, uint uid)
{
    // (never a link, a device or a pipe; the user's own file is the user's)
    const int fd = ::open(QFile::encodeName(file).constData(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) {
        return {};
    }
    QByteArray text;
    struct stat info;
    if (::fstat(fd, &info) == 0 && S_ISREG(info.st_mode) && info.st_size <= 64 * 1024 && (!ownedBy || info.st_uid == uid)) {
        text.resize(info.st_size);
        const ssize_t n = ::read(fd, text.data(), text.size());
        text.truncate(qMax<ssize_t>(0, n));
    }
    ::close(fd);
    return text;
}
}

void NewestTree::loadExclusions()
{
    // one list: names with * and ? on one side, folders (real paths inside the home) on the other
    const auto read = [](const Home &home, const QByteArray &text, QList<QRegularExpression> *names, QStringList *folders,
                         QList<QRegularExpression> *folderNames) {
        const QStringList lines = QString::fromUtf8(text).split(QLatin1Char('\n'), Qt::SkipEmptyParts);
        for (QString line : lines) {
            line = line.trimmed();
            if (line.isEmpty() || line.startsWith(QLatin1Char('#')) || line.size() > 1024
                || names->size() + folders->size() + (folderNames ? folderNames->size() : 0) >= 206) {
                continue;
            }
            const QString single = line.endsWith(QLatin1Char('/')) ? line.chopped(1) : QString();
            if (!single.isEmpty() && !single.contains(QLatin1Char('/')) && (single.contains(QLatin1Char('*')) || single.contains(QLatin1Char('?')))) {
                // a folder's name with * or ?: every folder of that name, at any depth (".*/" is the hidden ones)
                const QRegularExpression pattern = QRegularExpression::fromWildcard(single, Qt::CaseInsensitive);
                if (pattern.isValid() && folderNames) {
                    folderNames->append(pattern);
                }
            } else if (line.contains(QLatin1Char('/'))) {
                // a folder: of the home, unless the path is absolute ("~/" is the home too)
                if (line.startsWith(QLatin1String("~/"))) {
                    line.remove(0, 2);
                }
                QString folder = QDir::cleanPath(line.startsWith(QLatin1Char('/')) ? line : home.real + QLatin1Char('/') + line);
                if (home.path != home.real && isUnder(folder, home.path)) {
                    folder = home.real + folder.mid(home.path.size());
                }
                // (changes are told with real paths: a folder reached through a link is kept as what it leads to.
                // One that does not exist yet stays as written)
                if (const QString resolved = QFileInfo(folder).canonicalFilePath(); !resolved.isEmpty()) {
                    folder = resolved;
                }
                if (isUnder(folder, home.real) && folder != home.real) {
                    folders->append(folder);
                }
            } else {
                const QRegularExpression pattern = QRegularExpression::fromWildcard(line, Qt::CaseInsensitive);
                if (pattern.isValid()) {
                    names->append(pattern);
                }
            }
        }
    };
    // the folders recorded all the same: a path, with * and ? within one part of it
    const auto readKept = [](const Home &home, const QByteArray &text, QList<QRegularExpression> *patterns, QStringList *roots) {
        const QStringList lines = QString::fromUtf8(text).split(QLatin1Char('\n'), Qt::SkipEmptyParts);
        for (QString line : lines) {
            line = line.trimmed();
            if (line.isEmpty() || line.startsWith(QLatin1Char('#')) || line.size() > 1024 || patterns->size() >= 206) {
                continue;
            }
            if (line.startsWith(QLatin1String("~/"))) {
                line.remove(0, 2);
            }
            QString folder = QDir::cleanPath(line.startsWith(QLatin1Char('/')) ? line : home.real + QLatin1Char('/') + line);
            if (home.path != home.real && isUnder(folder, home.path)) {
                folder = home.real + folder.mid(home.path.size());
            }
            const qsizetype wild = folder.indexOf(QRegularExpression(QStringLiteral("[*?\\[]")));
            if (wild < 0) {
                // (changes are told with real paths: a folder reached through a link is kept as what it leads to)
                if (const QString resolved = QFileInfo(folder).canonicalFilePath(); !resolved.isEmpty()) {
                    folder = resolved;
                }
            }
            if (!isUnder(folder, home.real) || folder == home.real) {
                continue; // (inside the home: the home itself would be everything, hidden things included)
            }
            // (a * stops at a slash: one part of the path; the folder and everything below it)
            const QString inner = QRegularExpression::wildcardToRegularExpression(folder, QRegularExpression::UnanchoredWildcardConversion);
            const QRegularExpression pattern(QRegularExpression::anchoredPattern(QStringLiteral("(?:%1)(?:/.*)?").arg(inner)));
            if (!pattern.isValid()) {
                continue;
            }
            patterns->append(pattern);
            roots->append(wild < 0 ? folder : folder.left(folder.lastIndexOf(QLatin1Char('/'), wild)));
        }
    };
    // (nothing is left out by this program itself: the file for everyone comes with the hidden folders and files and
    // the disks of virtual machines in it, where one can see them and take them out)
    const QByteArray everyoneOut = readExclusions(QStringLiteral("/etc/ng-fsevents/exclude"), false, 0);
    const QByteArray everyoneIn = readExclusions(QStringLiteral("/etc/ng-fsevents/include"), false, 0);
    const QByteArray everyoneAlways = readExclusions(QStringLiteral("/etc/ng-fsevents/always"), false, 0);
    for (Home &home : m_homes) {
        home.excludedNames.clear();
        home.excludedFolders.clear();
        home.excludedFolderNames.clear();
        home.includedNames.clear();
        home.includedFolders.clear();
        home.includedFolderNames.clear();
        home.keptFolders.clear();
        home.keptRoots.clear();
        const QByteArray ownOut = readExclusions(home.real + QStringLiteral("/.config/ng-fsevents/exclude"), true, home.uid);
        const QByteArray ownIn = readExclusions(home.real + QStringLiteral("/.config/ng-fsevents/include"), true, home.uid);
        read(home, everyoneOut + '\n' + ownOut, &home.excludedNames, &home.excludedFolders, &home.excludedFolderNames);
        // the opposite list: where it has entries, only what they name is recorded (and of that, not what is left out)
        read(home, everyoneIn + '\n' + ownIn, &home.includedNames, &home.includedFolders, &home.includedFolderNames);
        const QByteArray ownAlways = readExclusions(home.real + QStringLiteral("/.config/ng-fsevents/always"), true, home.uid);
        readKept(home, everyoneAlways + '\n' + ownAlways, &home.keptFolders, &home.keptRoots);
    }
}

bool NewestTree::isExclusionFile(const QString &real, const QString &name) const
{
    if ((name != QLatin1String("exclude") && name != QLatin1String("include") && name != QLatin1String("always"))
        || !real.endsWith(QLatin1String("/.config/ng-fsevents"))) {
        return false;
    }
    const Home *home = homeFor(real);
    return home && real == home->real + QLatin1String("/.config/ng-fsevents");
}

bool NewestTree::excludedName(const QString &real, const QString &name) const
{
    const Home *home = homeFor(real);
    if (!home) {
        return false;
    }
    for (const QRegularExpression &pattern : home->excludedNames) {
        if (pattern.match(name).hasMatch()) {
            return true;
        }
    }
    return false;
}

bool NewestTree::includedName(const QString &real, const QString &name) const
{
    const Home *home = homeFor(real);
    if (!home || home->includedNames.isEmpty()) {
        return true; // (no list of names: every name)
    }
    for (const QRegularExpression &pattern : home->includedNames) {
        if (pattern.match(name).hasMatch()) {
            return true;
        }
    }
    return false;
}

int NewestTree::inclusions(uint uid) const
{
    const Home *home = homeOf(uid);
    return home ? home->includedNames.size() + home->includedFolders.size() + home->includedFolderNames.size() : 0;
}

int NewestTree::kept(uint uid) const
{
    const Home *home = homeOf(uid);
    return home ? home->keptFolders.size() : 0;
}

int NewestTree::exclusions(uint uid) const
{
    const Home *home = homeOf(uid);
    return home ? home->excludedNames.size() + home->excludedFolders.size() + home->excludedFolderNames.size() : 0;
}

bool NewestTree::mayHoldShown(const QString &real) const
{
    return shown(real, false, true);
}

bool NewestTree::shown(const QString &real, bool withGit, bool orAbove) const
{
    const Home *home = homeFor(real);
    if (!home) {
        return false;
    }
    // recorded all the same, hidden or left out ("always"); and (orAbove) the folders on the way to one of those
    for (const QRegularExpression &pattern : home->keptFolders) {
        if (pattern.match(real).hasMatch()) {
            return true;
        }
    }
    if (orAbove) {
        for (const QString &root : home->keptRoots) {
            if (isUnder(root, real)) {
                return true;
            }
        }
    }
    for (const QString &folder : home->excludedFolders) {
        if (isUnder(real, folder)) {
            return false; // left out by the user
        }
    }
    const QStringView inside = QStringView(real).mid(home->real.size());
    if (!home->includedFolders.isEmpty() || !home->includedFolderNames.isEmpty()) {
        // only some folders are recorded: this one must be one of them or inside one, by its path or by the name of
        // a folder on the way to it. (orAbove: or be above one, as the place another disk is mounted at can be;
        // a folder to record by name may be anywhere below)
        bool wanted = orAbove && !home->includedFolderNames.isEmpty();
        for (const QString &folder : home->includedFolders) {
            wanted = wanted || isUnder(real, folder) || real == folder || (orAbove && isUnder(folder, real));
        }
        if (!wanted) {
            for (const QStringView part : inside.split(QLatin1Char('/'), Qt::SkipEmptyParts)) {
                for (const QRegularExpression &pattern : home->includedFolderNames) {
                    wanted = wanted || pattern.matchView(part).hasMatch();
                }
            }
        }
        if (!wanted) {
            return false;
        }
    }
    if (home->excludedFolderNames.isEmpty()) {
        return true;
    }
    for (const QStringView part : inside.split(QLatin1Char('/'), Qt::SkipEmptyParts)) {
        if (withGit && part == QLatin1String(".git")) {
            continue;
        }
        for (const QRegularExpression &pattern : home->excludedFolderNames) {
            if (pattern.matchView(part).hasMatch()) {
                return false; // a folder of a name that is left out (the hidden ones, as the list comes)
            }
        }
    }
    return true;
}

QString NewestTree::named(uint uid, const QString &real) const
{
    const Home *own = homeOf(uid);
    const Home *owner = homeFor(real);
    if (!own || !owner || owner->real != own->real) {
        return {};
    }
    return own->path + real.mid(own->real.size());
}

bool NewestTree::touch(const QString &folder, qint64 when)
{
    // not in a user's home: not kept. Inside a hidden folder (caches, settings, containers...): what a file
    // manager does not show does not count
    if (!shown(folder, true)) {
        return false;
    }
    const Home *home = homeFor(folder);
    QString current = folder;
    for (;;) {
        qint64 &value = m_newest[current];
        if (value >= when) {
            break; // the folders above are at least as recent already
        }
        value = when;
        m_dirty = true;
        if (current == home->real) {
            break;
        }
        current = current.left(current.lastIndexOf(QLatin1Char('/')));
        if (current.isEmpty()) {
            break;
        }
    }
    return true;
}

void NewestTree::touchAll(qint64 when)
{
    // what was lost may be about any folder, also one nothing is recorded for: one date that every answer is
    // held against, not a date on each entry
    if (when > m_overflow) {
        m_overflow = when;
        m_dirty = true;
    }
}

qint64 NewestTree::newest(uint uid, const QString &folder, bool *allowed) const
{
    *allowed = false;
    const Home *own = homeOf(uid);
    if (!own) {
        return 0;
    }
    QString real = QDir::cleanPath(folder);
    if (own->path != own->real && isUnder(real, own->path)) {
        real = own->real + real.mid(own->path.size()); // asked through the home's link
    }
    // the deepest home that holds it must be the caller's: another user's home may lie inside this one
    const Home *owner = homeFor(real);
    if (!owner || owner->real != own->real) {
        return 0;
    }
    *allowed = true;
    return qMax(m_newest.value(real, 0), m_overflow);
}

QStringList NewestTree::changedSince(uint uid, qint64 since, int limit) const
{
    QStringList folders;
    const Home *own = homeOf(uid);
    if (!own) {
        return folders;
    }
    if (m_overflow >= since) {
        return {own->path}; // events were lost since then: the whole home counts as changed
    }
    for (auto it = m_newest.cbegin(); it != m_newest.cend() && folders.size() < limit; ++it) {
        if (it.value() < since) {
            continue;
        }
        const Home *owner = homeFor(it.key());
        if (owner && owner->real == own->real) {
            folders.append(own->path + it.key().mid(own->real.size()));
        }
    }
    return folders;
}

QString NewestTree::homeRootOf(const QString &real) const
{
    const Home *home = homeFor(real);
    return home ? home->real : QString();
}

QString NewestTree::realHomeOf(uint uid) const
{
    const Home *home = homeOf(uid);
    return home ? home->real : QString();
}

qint64 NewestTree::overflowedAt() const
{
    return m_overflow;
}

void NewestTree::expire(qint64 now)
{
    constexpr qint64 keep = 180LL * 24 * 3600;
    constexpr int most = 200000;
    const auto before = m_newest.size();
    m_newest.removeIf([now](const std::pair<const QString &, qint64 &> &entry) {
        return now - entry.second > keep;
    });
    if (m_newest.size() > most) {
        QList<qint64> times = m_newest.values();
        std::nth_element(times.begin(), times.begin() + (times.size() - most), times.end());
        const qint64 oldestKept = times.at(times.size() - most);
        m_newest.removeIf([oldestKept](const std::pair<const QString &, qint64 &> &entry) {
            return entry.second < oldestKept;
        });
        // (several as old as the oldest kept: as many of those as it takes go too)
        for (auto it = m_newest.begin(); it != m_newest.end() && m_newest.size() > most;) {
            it = it.value() == oldestKept ? m_newest.erase(it) : std::next(it);
        }
    }
    m_dirty |= m_newest.size() != before;
}

bool NewestTree::load(const QString &file)
{
    QFile f(file);
    if (!f.open(QIODevice::ReadOnly)) {
        return false;
    }
    QDataStream stream(&f);
    quint32 magic = 0;
    stream >> magic;
    if (magic != s_magic) {
        return false;
    }
    QHash<QString, qint64> loaded;
    qint64 overflow = 0;
    stream >> loaded >> overflow;
    if (stream.status() != QDataStream::Ok) {
        return false;
    }
    // only what is still inside a home
    for (auto it = loaded.cbegin(); it != loaded.cend(); ++it) {
        if (homeFor(it.key())) {
            m_newest.insert(it.key(), it.value());
        }
    }
    m_overflow = overflow;
    return true;
}

bool NewestTree::save(const QString &file) const
{
    QSaveFile f(file);
    if (!f.open(QIODevice::WriteOnly)) {
        return false;
    }
    f.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner); // root only: it lists folder names
    QDataStream stream(&f);
    stream << s_magic << m_newest << m_overflow;
    if (!f.commit()) {
        return false;
    }
    m_dirty = false;
    return true;
}

bool NewestTree::isDirty() const
{
    return m_dirty;
}
