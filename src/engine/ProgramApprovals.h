// ProgramApprovals: which programs the user has agreed that WakeDeck may run
// for a saved computer. A profile can come from someone else's file, and a
// custom client or a wake command in it is a program that would run on this
// Mac, so each one is run only after it was approved here.
//
// The approvals live in a file beside the profiles store, never inside it: an
// imported profile cannot bring its own approval. Only fingerprints are stored.
#pragma once

#include <QString>
#include <QStringList>
#include <optional>
#include <set>
#include <vector>

#include "Profile.h"
#include "ProgramUse.h"

namespace wakedeck {

// The program behind each part of a profile, or nothing when that part runs
// none that needs approval: no client, Moonlight found automatically or named
// by its usual place in Applications, a magic packet.
//
// For Moonlight elsewhere the arguments are always "stream {host} {app}":
// WakeDeck writes the real ones, so picking another app asks nothing again.
std::optional<ProgramUse> clientProgram(const ClientConfig& client);
std::optional<ProgramUse> wakeProgram(const WakeConfig& wake);
std::optional<ProgramUse> backupWakeProgram(const WakeConfig& wake);
std::vector<ProgramUse> programsToApprove(const Profile& profile);  // all of them, wake first

class ProgramApprovals {
public:
    // "approvals.json" beside the default "profiles.json"; "<name>.approvals.json"
    // beside a store called "<name>.json".
    static QString pathBeside(const QString& storePath);
    // SHA-256 (hex) of the program path and each argument, every one preceded by
    // its length, so no two different commands ever read the same.
    static QString key(const QString& program, const QStringList& arguments);

    explicit ProgramApprovals(QString path);
    const QString& path() const { return path_; }

    // Read from the file every time. A missing or unreadable file approves nothing.
    bool isApproved(const ProgramUse& use) const;
    std::vector<ProgramUse> unapproved(const Profile& profile) const;

    // Adds to what is approved. False (with a reason) when it cannot be written.
    bool approve(const std::vector<ProgramUse>& uses, QString* error = nullptr) const;

    // After the user typed or chose programs and saved: approves those in `after`
    // that were not in `before` (nullptr for a new computer). What was there
    // already, perhaps imported and never looked at, stays as it was.
    bool approveTyped(const Profile* before, const Profile& after, QString* error = nullptr) const;

    // For people who used WakeDeck before 2.0: their programs already ran without
    // asking, so they are approved the first time 2.0 opens their store. Does
    // something only when `storedVersion` (ProfileStore::LoadResult) is 1 or 2 and
    // there is no approvals file yet; it always leaves one behind, so it happens once.
    // Call it after every load, before anything is added to the store.
    bool approveExisting(int storedVersion, const std::vector<Profile>& profiles, QString* error = nullptr) const;

private:
    struct Contents {
        std::set<QString> keys;
        bool newer = false;  // written by a later WakeDeck: approves nothing here and is not replaced
    };
    Contents read() const;
    bool add(const std::vector<ProgramUse>& uses, QString* error) const;  // the lock is held

    QString path_;
};

}  // namespace wakedeck
