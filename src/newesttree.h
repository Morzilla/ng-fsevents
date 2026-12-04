// SPDX-License-Identifier: LGPL-2.1-or-later
#pragma once

#include <QHash>
#include <QList>
#include <QRegularExpression>
#include <QString>
#include <QStringList>

/**
 * For each user's home: when something last changed under each folder, at any depth. A change in a folder
 * moves the date of that folder and of every folder above it, up to the home. Changes outside the homes are
 * dropped at once and never kept.
 */
class NewestTree
{
public:
    struct Home {
        uint uid = 0;
        QString path; // as the account names it, no trailing slash
        QString real; // where it really is (the home may be a link): what the kernel reports
        // what the user (and the administrator) asked to leave out: see loadExclusions()
        QList<QRegularExpression> excludedNames;
        QStringList excludedFolders; // real paths
        QList<QRegularExpression> excludedFolderNames; // folders by name, at any depth (".*": the hidden ones)
        QList<QRegularExpression> includedNames; // where not empty, only these names are recorded
        QStringList includedFolders; // where not empty, only what is in these folders (real paths)
        QList<QRegularExpression> includedFolderNames; // ... or in folders of these names, at any depth
        // folders recorded all the same, hidden or left out ("always": see loadExclusions()): each a pattern for the
        // folder and what is below it, and the part of its path before any * or ? (where it may be)
        QList<QRegularExpression> keptFolders;
        QStringList keptRoots;
    };

    /** The homes of the human users (uid >= UID_MIN in /etc/login.defs, 1000 if not set). */
    static QList<Home> userHomes();

    explicit NewestTree(const QList<Home> &homes);

    /** Something changed in @p folder at @p when (seconds since the epoch). Returns false when it was not kept:
     *  outside every home, or inside a hidden folder (like a file manager, which hides them; .git still counts). */
    bool touch(const QString &folder, qint64 when);
    /** Everything is to be considered changed from @p when on (the kernel queue overflowed: events were lost).
     *  Also the folders nothing was recorded for yet. */
    void touchAll(qint64 when);

    /** Whether @p uid has a home here. */
    bool hasHome(uint uid) const;
    /** When something last changed under @p folder (0: nothing seen since the journal began). @p folder is named
     *  as the user names it (through the home as the account has it, or where it really is). @p allowed is false
     *  when the folder is not @p uid's: outside the home, or in another user's home that lies inside it. */
    qint64 newest(uint uid, const QString &folder, bool *allowed) const;
    /** The folders of @p uid's home that changed at @p since or later, at most @p limit of them, named through the
     *  home as the account has it. Never a folder of another user's home that lies inside it. */
    QStringList changedSince(uint uid, qint64 since, int limit) const;

    /** Whether @p real (a folder as the kernel reports it) is in a home and not inside a hidden folder: what a
     *  file manager shows. .git counts for the dates of the folders (@p withGit), not as something shown. */
    bool shown(const QString &real, bool withGit = false, bool orAbove = false) const;
    /** The same for the place a filesystem is mounted at: also true above a folder the "only these" list names,
     *  as that filesystem holds what is to be recorded. */
    bool mayHoldShown(const QString &real) const;
    /** @p real as @p uid names it (through the home as the account has it); empty when it is not @p uid's. */
    QString named(uint uid, const QString &real) const;

    /**
     * Reads what is to be left out for each home: /etc/ng-fsevents/exclude (everyone) and
     * ~/.config/ng-fsevents/exclude (that user). One entry per line, # for comments:
     *   *.iso          files by name, with * and ? (upper and lower case alike): no entry in the journal of the files
     *   KVM/           a folder of the home (or an absolute path): nothing in it is recorded
     *   temp-?/        a folder's name with * or ?: every folder of that name, at any depth. The file for everyone
     *                  comes with the hidden files and folders written this way (a dot and a star, with and without
     *                  the slash)
     * The opposite list, in files named "include" beside those: where it has entries, only the names and the
     * folders it lists are recorded (names and folders each on their own: with both, a file must match both).
     * And the exceptions, in files named "always" beside those: folders recorded all the same, even hidden or left
     * out by the lists above (programs that keep the user's own files in a hidden place: Telegram's downloads). One
     * folder a line, of the home or absolute, "~/" for the home too, * and ? within one part of the path:
     *   ~/.var/app/org.telegram.desktop/data/TelegramDesktop/tdata/temp_data/
     * (a star stands for one part of the path: any application's folder in ~/.var/app, not the folders below it)
     * Names left out ("*.iso", hidden files) stay out in those folders too.
     * The user's file is read as it is (a regular file of that user, at most 64 KiB), never followed as a link.
     */
    void loadExclusions();
    /** Whether a change to @p name in @p real (a folder) is the user's exclusion file: then loadExclusions() is due. */
    bool isExclusionFile(const QString &real, const QString &name) const;
    /** Whether the user left files called @p name out (@p real: the folder it is in). */
    bool excludedName(const QString &real, const QString &name) const;
    /** How many exclusions @p uid's home has. */
    int exclusions(uint uid) const;
    /** How many folders @p uid's "always" lists have (the one for everyone and the user's). */
    int kept(uint uid) const;
    /** How many entries @p uid's "only these" list has (0: everything is recorded). */
    int inclusions(uint uid) const;
    /** Whether @p name in @p real may be recorded by the "only these" list of names (true when there is none). */
    bool includedName(const QString &real, const QString &name) const;

    /** The real path of the home @p real is in, or an empty string. */
    QString homeRootOf(const QString &real) const;
    /** The real path of @p uid's home, or an empty string. */
    QString realHomeOf(uint uid) const;
    /** When events were last lost (0: never). */
    qint64 overflowedAt() const;
    /** Drops the folders nothing happened in for half a year, and the oldest beyond 200 000: the table does not
     *  grow for ever (a folder that is not in it answers 0, "nothing seen"). */
    void expire(qint64 now);

    bool load(const QString &file);
    bool save(const QString &file) const;
    bool isDirty() const;

private:
    /** The home @p real (a path as the kernel reports it) belongs to: the deepest one that holds it. */
    const Home *homeFor(const QString &real) const;
    const Home *homeOf(uint uid) const;

    QList<Home> m_homes;
    QHash<QString, qint64> m_newest; // real folder path -> seconds since the epoch
    qint64 m_overflow = 0; // events were lost then: nothing is older than this
    mutable bool m_dirty = false;
};
