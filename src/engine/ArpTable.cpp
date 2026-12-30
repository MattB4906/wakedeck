#include "ArpTable.h"

#include <QProcess>
#include <QRegularExpression>
#include <QTimer>
#include <algorithm>
#include <utility>

namespace wakedeck {
namespace {

// "0:0:5e:0:53:2a": arp leaves out leading zeros, which MacAddress::parse does not accept.
std::optional<MacAddress> macFromArpText(const QString& text) {
    const QStringList parts = text.split(QLatin1Char(':'));
    if (parts.size() != static_cast<qsizetype>(MacAddress::kLength)) return std::nullopt;
    MacAddress::Bytes bytes{};
    for (std::size_t i = 0; i < bytes.size(); ++i) {
        bool ok = false;
        const uint value = parts[static_cast<qsizetype>(i)].toUInt(&ok, 16);
        if (!ok || value > 0xFF) return std::nullopt;
        bytes[i] = static_cast<std::uint8_t>(value);
    }
    return MacAddress(bytes);
}

// The lowest bit of the first byte marks an address of a group, broadcast included.
bool isOneDevice(const MacAddress& mac) {
    return (mac.bytes()[0] & 1) == 0 && mac != MacAddress(MacAddress::Bytes{});
}

}  // namespace

std::vector<ArpEntry> parseArpTable(const QByteArray& output) {
    static const QRegularExpression line(QStringLiteral("\\((\\d+\\.\\d+\\.\\d+\\.\\d+)\\) at ([0-9A-Fa-f:]+) "));
    std::vector<ArpEntry> entries;
    for (const QByteArray& raw : output.split('\n')) {
        const auto match = line.match(QString::fromUtf8(raw) + QLatin1Char(' '));
        if (!match.hasMatch()) continue;
        const auto mac = macFromArpText(match.captured(2));
        if (mac && isOneDevice(*mac)) entries.push_back(ArpEntry{match.captured(1), *mac});
    }
    return entries;
}

std::optional<MacAddress> macFromArp(const std::vector<ArpEntry>& entries, const QString& address) {
    const QString wanted = address.trimmed();
    const auto it = std::find_if(entries.begin(), entries.end(), [&wanted](const ArpEntry& e) { return e.address == wanted; });
    if (it == entries.end()) return std::nullopt;
    const bool shared = std::any_of(entries.begin(), entries.end(), [&it](const ArpEntry& e) {
        return e.mac == it->mac && e.address != it->address;
    });
    return shared ? std::nullopt : std::make_optional(it->mac);
}

ProcessArpReader::ProcessArpReader(QObject* parent, QString program, int limitMs)
    : ArpReader(parent), program_(std::move(program)), limitMs_(limitMs) {}

void ProcessArpReader::start() {
    if (started_) return;
    started_ = true;
    auto* process = new QProcess(this);
    process->setProgram(program_);
    process->setArguments({QStringLiteral("-a"), QStringLiteral("-n")});
    process->setStandardInputFile(QProcess::nullDevice());
    connect(process, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        // Queued: QProcess may report this from inside start().
        if (error == QProcess::FailedToStart) QTimer::singleShot(0, this, [this] { finish(QByteArray()); });
    });
    connect(process, &QProcess::finished, this, [this, process](int exitCode, QProcess::ExitStatus status) {
        const bool good = status == QProcess::NormalExit && exitCode == 0;
        finish(good ? process->readAllStandardOutput() : QByteArray());
    });
    QTimer::singleShot(limitMs_, this, [this, process] {
        if (done_) return;
        process->disconnect(this);
        process->kill();
        finish(QByteArray());
    });
    process->start();
}

void ProcessArpReader::finish(const QByteArray& output) {
    if (done_) return;
    done_ = true;
    emit finished(parseArpTable(output));
}

ArpReader* makeArpReader(QObject* parent) {
    return new ProcessArpReader(parent);
}

}  // namespace wakedeck
