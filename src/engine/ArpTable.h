// ArpTable: the list macOS keeps of the devices this Mac recently exchanged
// packets with on its own network, and the MAC address of each. WakeDeck reads
// it once, to fill in the MAC address of a computer being set up. Reading it
// sends nothing, and a computer on another network is never in it.
#pragma once

#include <QByteArray>
#include <QObject>
#include <QString>
#include <functional>
#include <optional>
#include <vector>

#include "core/MacAddress.h"

namespace wakedeck {

struct ArpEntry {
    QString address;  // dotted IPv4
    MacAddress mac;
};

// Reads the lines of "arp -a -n", such as
// "? (192.168.1.10) at 0:0:5e:0:53:2a on en0 ifscope [ethernet]". Entries
// without an answer yet, broadcast, multicast and all-zero addresses are left out.
std::vector<ArpEntry> parseArpTable(const QByteArray& output);

// The MAC address behind `address`. Nothing when it is not listed, or when the
// same MAC address answers for several addresses: that is usually a router
// speaking for others, and a wake request to it would wake nobody.
std::optional<MacAddress> macFromArp(const std::vector<ArpEntry>& entries, const QString& address);

// Reads the table once. Emits finished() exactly once, never from inside
// start(); empty when it could not be read.
class ArpReader : public QObject {
    Q_OBJECT
public:
    explicit ArpReader(QObject* parent = nullptr) : QObject(parent) {}
    virtual void start() = 0;

signals:
    void finished(const std::vector<wakedeck::ArpEntry>& entries);
};

// Runs macOS's own arp tool, which is killed when it takes too long.
class ProcessArpReader final : public ArpReader {
    Q_OBJECT
public:
    static constexpr int kDefaultLimitMs = 3000;

    explicit ProcessArpReader(QObject* parent = nullptr, QString program = QStringLiteral("/usr/sbin/arp"),
                              int limitMs = kDefaultLimitMs);
    void start() override;

private:
    void finish(const QByteArray& output);

    QString program_;
    int limitMs_;
    bool started_ = false;
    bool done_ = false;
};

// May return nullptr, which means "do not look".
using ArpReaderFactory = std::function<ArpReader*(QObject* parent)>;
ArpReader* makeArpReader(QObject* parent);

}  // namespace wakedeck
