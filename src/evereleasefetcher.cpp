/*
 * SPDX-License-Identifier: Apache-2.0
 * Copyright (C) 2025 ZEDEDA, Inc.
 */

#include "evereleasefetcher.h"
#include "curlfetcher.h"

#include <QDebug>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMap>
#include <QPair>
#include <QRegularExpression>
#include <QUrl>
#include <algorithm>
#include <limits>

// GitHub API: 100 releases per page (maximum). EVE has more than 400
// releases, so the list is read in pages; see MIN_PAGES and MAX_PAGES.
static const char *RELEASES_URL_TEMPLATE =
    "https://api.github.com/repos/lf-edge/eve/releases?per_page=100&page=%1";

// ── Constructor ───────────────────────────────────────────────────────────────

EveReleaseFetcher::EveReleaseFetcher(QObject *parent)
    : QObject(parent)
{
    _statusMessage = tr("No releases loaded");
}

// ── Private helpers ───────────────────────────────────────────────────────────

void EveReleaseFetcher::setLoading(bool v)
{
    if (_loading == v) return;
    _loading = v;
    emit loadingChanged();
}

void EveReleaseFetcher::setFetchFailed(bool v)
{
    if (_fetchFailed == v) return;
    _fetchFailed = v;
    emit fetchFailedChanged();
}

void EveReleaseFetcher::setStatusMessage(const QString &msg)
{
    if (_statusMessage == msg) return;
    _statusMessage = msg;
    emit statusMessageChanged();
}

// ── Release list settings ─────────────────────────────────────────────────────

void EveReleaseFetcher::setReleaseFilter(const QString &v)
{
    // Anything unknown means the default
    const QString f = (v == QLatin1String("nonLts") || v == QLatin1String("all"))
                      ? v : QStringLiteral("lts");
    if (_releaseFilter == f) return;
    _releaseFilter = f;
    emit releaseFilterChanged();
    // Re-emit releasesReady so the QML version combo model is refreshed
    if (!_releases.isEmpty() && !_loading)
        emit releasesReady();
    fetchMoreIfNeeded();
}

void EveReleaseFetcher::setMaxMajors(int v)
{
    if (v < 0) v = 0;
    if (_maxMajors == v) return;
    _maxMajors = v;
    emit maxMajorsChanged();
    if (!_releases.isEmpty() && !_loading)
        emit releasesReady();
    fetchMoreIfNeeded();
}

void EveReleaseFetcher::setShowEarlierPatches(bool v)
{
    if (_showEarlierPatches == v) return;
    _showEarlierPatches = v;
    emit showEarlierPatchesChanged();
    if (!_releases.isEmpty() && !_loading)
        emit releasesReady();
}

// ── Network fetch ─────────────────────────────────────────────────────────────

void EveReleaseFetcher::fetchReleases()
{
    if (_loading) return;     // Don't overlap fetches

    setLoading(true);
    setFetchFailed(false);
    setStatusMessage(tr("Loading releases…"));
    _releases.clear();
    _exhausted = false;
    fetchPage(1);
}

void EveReleaseFetcher::fetchPage(int page)
{
    _currentPage = page;
    QString url = QString::fromLatin1(RELEASES_URL_TEMPLATE).arg(page);
    auto *fetcher = new CurlFetcher(this);
    connect(fetcher, &CurlFetcher::finished, this, &EveReleaseFetcher::onFetchFinished);
    connect(fetcher, &CurlFetcher::error,    this, &EveReleaseFetcher::onFetchError);
    fetcher->fetch(QUrl(url));
}

void EveReleaseFetcher::onFetchFinished(const QByteArray &data,
                                        const QUrl & /*url*/,
                                        const QUrl & /*effectiveUrl*/)
{
    // Raw entry count (not the number of releases with assets), so a page
    // full of releases without installer images does not end the paging.
    const int pageEntries = parseReleases(data);
    if (pageEntries < PER_PAGE)
        _exhausted = true;      // a page that is not full is the last one

    if (needsMorePages()) {
        setStatusMessage(tr("Loading releases… (page %1)").arg(_currentPage + 1));
        fetchPage(_currentPage + 1);
        return;
    }

    finishFetch();
}

bool EveReleaseFetcher::needsMorePages() const
{
    if (_exhausted || _currentPage >= MAX_PAGES)
        return false;
    if (_currentPage < MIN_PAGES)
        return true;
    // Beyond the pages that are always read: only if the settings ask for
    // more major versions than have been found so far.
    return _maxMajors == 0 || filteredMajors().size() < _maxMajors;
}

void EveReleaseFetcher::fetchMoreIfNeeded()
{
    // Nothing loaded yet (or a load is running, which checks by itself)
    if (_loading || _currentPage == 0 || _releases.isEmpty())
        return;
    if (!needsMorePages())
        return;
    setLoading(true);
    setFetchFailed(false);
    setStatusMessage(tr("Loading releases… (page %1)").arg(_currentPage + 1));
    fetchPage(_currentPage + 1);
}

void EveReleaseFetcher::finishFetch()
{
    // Newest first. Lookups go by version string; versions() does its own
    // ordering by version number.
    std::sort(_releases.begin(), _releases.end(),
              [](const ReleaseInfo &a, const ReleaseInfo &b) {
                  return a.publishedAt > b.publishedAt;
              });

    setLoading(false);

    if (_releases.isEmpty()) {
        setFetchFailed(true);
        setStatusMessage(tr("No EVE OS releases found"));
        emit fetchFailed(tr("No installer assets found in the EVE OS GitHub releases"));
    } else {
        setFetchFailed(false);
        setStatusMessage(tr("Ready — %1 releases available").arg(_releases.size()));
        emit releasesReady();
    }
}

void EveReleaseFetcher::onFetchError(const QString &errorMessage, const QUrl & /*url*/)
{
    qWarning() << "EveReleaseFetcher: fetch error on page" << _currentPage << ":" << errorMessage;

    // A later page failed (for example GitHub's request limit): the releases
    // read so far are the newest ones, so list those and say that the list
    // is not complete.
    if (_currentPage > 1 && !_releases.isEmpty()) {
        --_currentPage;         // this page was not read; a later attempt asks for it again
        finishFetch();
        emit fetchIncomplete(errorMessage);
        return;
    }

    setLoading(false);
    setFetchFailed(true);
    setStatusMessage(tr("Error: %1").arg(errorMessage));
    emit fetchFailed(errorMessage);
}

// ── Decompressed size of compressed images ───────────────────────────────────

// A zstd frame header is at most 18 bytes (4 magic + 1 descriptor + 1 window
// + 4 dictionary id + 8 content size); ask for a little more than that.
static const qint64 ZSTD_HEADER_PROBE_BYTES = 64;

qint64 EveReleaseFetcher::zstdFrameContentSize(const QByteArray &head)
{
    // Layout per RFC 8878, section 3.1.1.1 (all integers little-endian):
    //   Magic_Number (4) | Frame_Header_Descriptor (1) | [Window_Descriptor (1)]
    //   | [Dictionary_ID (0/1/2/4)] | [Frame_Content_Size (0/1/2/4/8)]
    const auto *b = reinterpret_cast<const unsigned char *>(head.constData());
    const qsizetype n = head.size();
    if (n < 6 || b[0] != 0x28 || b[1] != 0xB5 || b[2] != 0x2F || b[3] != 0xFD)
        return 0;

    const unsigned descriptor   = b[4];
    const unsigned fcsFlag      = descriptor >> 6;
    const bool     singleSegment = (descriptor >> 5) & 1;
    const unsigned dictFlag     = descriptor & 3;
    if (descriptor & 0x08)      // reserved bit must be zero
        return 0;

    static const int dictBytes[4] = {0, 1, 2, 4};
    static const int fcsBytesTab[4] = {0, 2, 4, 8};
    int fcsBytes = fcsBytesTab[fcsFlag];
    if (fcsFlag == 0 && singleSegment)
        fcsBytes = 1;
    if (fcsBytes == 0)          // frame does not state its content size
        return 0;

    qsizetype pos = 5;
    if (!singleSegment)
        pos += 1;               // Window_Descriptor
    pos += dictBytes[dictFlag];
    if (n < pos + fcsBytes)
        return 0;

    quint64 value = 0;
    for (int i = fcsBytes - 1; i >= 0; --i)
        value = (value << 8) | b[pos + i];
    if (fcsBytes == 2)
        value += 256;           // the 2-byte form is stored with an offset
    if (value > quint64(std::numeric_limits<qint64>::max()))
        return 0;
    return qint64(value);
}

void EveReleaseFetcher::probeImageSize(const QString &url)
{
    if (url.isEmpty() || !url.endsWith(QLatin1String(".zst"), Qt::CaseInsensitive))
        return;
    if (_imageSizes.contains(url))
        return;                 // already known
    const QUrl requestUrl(url);
    if (_pendingProbes.contains(requestUrl))
        return;                 // already on its way

    const bool wasIdle = _pendingProbes.isEmpty();
    _pendingProbes.insert(requestUrl, url);
    if (wasIdle)
        emit probingImageSizeChanged();

    auto *fetcher = new CurlFetcher(this);
    fetcher->setFirstBytesOnly(ZSTD_HEADER_PROBE_BYTES);
    connect(fetcher, &CurlFetcher::finished, this, &EveReleaseFetcher::onProbeFinished);
    connect(fetcher, &CurlFetcher::error,    this, &EveReleaseFetcher::onProbeError);
    fetcher->fetch(requestUrl);
}

qint64 EveReleaseFetcher::imageSize(const QString &url) const
{
    return _imageSizes.value(url, 0);
}

void EveReleaseFetcher::onProbeFinished(const QByteArray &data,
                                        const QUrl &url,
                                        const QUrl & /*effectiveUrl*/)
{
    const qint64 size = zstdFrameContentSize(data);
    if (size <= 0)
        qWarning() << "EveReleaseFetcher: no content size in the zstd header of" << url.toString();
    finishProbe(url, size);
}

void EveReleaseFetcher::onProbeError(const QString &errorMessage, const QUrl &url)
{
    qWarning() << "EveReleaseFetcher: could not read the image size of" << url.toString()
               << "-" << errorMessage;
    finishProbe(url, 0);
}

void EveReleaseFetcher::finishProbe(const QUrl &url, qint64 size)
{
    const QString assetUrl = _pendingProbes.take(url);
    if (!assetUrl.isEmpty() && size > 0) {
        _imageSizes.insert(assetUrl, size);
        emit imageSizeKnown(assetUrl, size);
    }
    if (_pendingProbes.isEmpty())
        emit probingImageSizeChanged();
}

// ── JSON parsing ──────────────────────────────────────────────────────────────

int EveReleaseFetcher::parseReleases(const QByteArray &json)
{
    QJsonParseError err;
    QJsonDocument doc = QJsonDocument::fromJson(json, &err);
    if (err.error != QJsonParseError::NoError) {
        qWarning() << "EveReleaseFetcher: JSON parse error:" << err.errorString();
        return 0;
    }

    if (!doc.isArray()) {
        qWarning() << "EveReleaseFetcher: expected JSON array";
        return 0;
    }

    const QJsonArray releases = doc.array();
    int entryCount = releases.size();
    for (const QJsonValue &rv : releases) {
        QJsonObject ro = rv.toObject();

        // Skip drafts and pre-releases (RCs, betas).
        // Note: if the EVE team marks a stable LTS release as prerelease=true by
        // mistake, it will be hidden here. Ask them to fix the release on GitHub.
        if (ro["draft"].toBool() || ro["prerelease"].toBool())
            continue;

        QString tagName = ro["tag_name"].toString().trimmed();
        if (tagName.isEmpty())
            continue;

        // Detect LTS: EVE tags its LTS releases "X.Y.Z-lts". That suffix is the
        // only reliable signal — the minor version's parity is not (14.5.5-lts
        // is an LTS release with an odd minor), so no guessing from the number.
        static const QRegularExpression ltsTagRe(
            QStringLiteral("^v?(\\d+)\\.(\\d+)\\.(\\d+)-lts$"),
            QRegularExpression::CaseInsensitiveOption);
        const QRegularExpressionMatch ltsMatch = ltsTagRe.match(tagName);
        const bool isLts = ltsMatch.hasMatch();

        // The version numbers of any release, for ordering the list and for
        // counting major versions. A tag may carry a suffix (17.0.1-lts).
        static const QRegularExpression versionRe(
            QStringLiteral("^v?(\\d+)\\.(\\d+)\\.(\\d+)(?![\\d.])"));
        const QRegularExpressionMatch versionMatch = versionRe.match(tagName);

        // Parse publication date for chronological sorting
        QDateTime publishedAt = QDateTime::fromString(
            ro["published_at"].toString(), Qt::ISODate);

        // Collect installer assets (.raw preferred, .iso as fallback)
        QList<AssetInfo> assets;
        QList<AssetInfo> isoAssets;
        QList<AssetInfo> netTarAssets;
        const QJsonArray assetArr = ro["assets"].toArray();
        for (const QJsonValue &av : assetArr) {
            QJsonObject ao = av.toObject();
            QString name = ao["name"].toString();

            // Accept installer assets in all supported formats:
            //   .installer.raw      — uncompressed raw image (preferred)
            //   .installer.raw.zst  — zstd-compressed raw (libarchive decompresses on the fly)
            //   .installer.img      — gzip-compressed raw image used by older EVE releases (≤12.x);
            //                         same disk image content as .raw, libarchive decompresses it
            //   .installer.iso      — ISO image (no config-partition customization)
            // Kept separately: .installer-net.tar (network boot archive: not for a
            // drive, but it can be saved as a file with the configuration in it)
            {
                const QLatin1String netTarSuffix(".installer-net.tar");
                if (name.endsWith(netTarSuffix)) {
                    const QStringList p = name.chopped(netTarSuffix.size()).split(QLatin1Char('.'));
                    if (p.size() >= 3) {
                        AssetInfo tar;
                        tar.arch = p[0];
                        tar.hypervisor = p[1];
                        tar.platform = p.mid(2).join(QLatin1Char('.'));
                        tar.downloadUrl = ao["browser_download_url"].toString();
                        tar.size = ao["size"].toVariant().toLongLong();
                        netTarAssets.append(tar);
                    }
                    continue;
                }
            }
            bool isRawZst = name.endsWith(QLatin1String(".installer.raw.zst"));
            bool isRaw    = !isRawZst && (name.endsWith(QLatin1String(".installer.raw"))
                                       || name.endsWith(QLatin1String(".installer.img")));
            bool isIso    = !isRaw && !isRawZst && name.endsWith(QLatin1String(".installer.iso"));
            if (!isRaw && !isRawZst && !isIso)
                continue;

            // Determine suffix length to strip to get "{arch}[.{hv}.{platform}]" prefix
            int suffixLen;
            if (isRawZst)  suffixLen = QStringLiteral(".installer.raw.zst").length();
            else if (isIso) suffixLen = QStringLiteral(".installer.iso").length();
            else if (name.endsWith(QLatin1String(".installer.img")))
                           suffixLen = QStringLiteral(".installer.img").length();
            else           suffixLen = QStringLiteral(".installer.raw").length();

            // Modern: {arch}.{hv}.{platform}.installer.*  (≥3 parts)
            // Legacy:  {arch}.installer.img                (1 part, older EVE ≤12.x)
            QString prefix = name.chopped(suffixLen);
            QStringList parts = prefix.split(QLatin1Char('.'));
            if (parts.isEmpty())
                continue;

            AssetInfo asset;
            asset.arch       = parts[0];
            asset.hypervisor = parts.size() >= 2 ? parts[1] : QStringLiteral("kvm");
            asset.platform   = parts.size() >= 3 ? parts.mid(2).join(QLatin1Char('.')) : QStringLiteral("generic");
            asset.downloadUrl = ao["browser_download_url"].toString();
            asset.size        = ao["size"].toVariant().toLongLong();
            asset.isIso       = isIso;
            // .raw.zst is zstd-compressed and .installer.img is gzip-compressed;
            // for both, the asset size is the compressed size, not the image size.
            asset.isCompressed = isRawZst
                              || name.endsWith(QLatin1String(".installer.img"));

            // Sanity-check: a real EVE installer is always >250 MB even when compressed.
            // Tiny assets in old releases are bootstrap/netboot files, not full disk images.
            static constexpr qint64 MIN_INSTALLER_BYTES = 250LL * 1024 * 1024; // 250 MB
            if (asset.size > 0 && asset.size < MIN_INSTALLER_BYTES)
                continue;

            if (isIso)
                isoAssets.append(asset);

            // Priority: .raw.zst (1) > .raw / legacy .img (2) > .iso (3)
            // For each arch/hv/platform combo keep only the highest-priority asset.
            // The zstd-compressed raw image is preferred over the plain one: it is
            // the same disk image, a much smaller download, and it is decompressed
            // on the fly while writing.
            int newPriority = isRawZst ? 1 : isRaw ? 2 : 3;

            bool replaced = false;
            for (int i = 0; i < assets.size(); ++i) {
                if (assets[i].arch == asset.arch
                    && assets[i].hypervisor == asset.hypervisor
                    && assets[i].platform == asset.platform) {
                    // Replace existing only if new asset has higher priority
                    int existingPriority = assets[i].isIso ? 3
                                        : assets[i].downloadUrl.endsWith(QLatin1String(".zst")) ? 1 : 2;
                    if (newPriority < existingPriority)
                        assets[i] = asset;
                    replaced = true;
                    break;
                }
            }
            if (replaced)
                goto nextAsset;

            assets.append(asset);
            nextAsset:;
        }

        if (assets.isEmpty())
            continue;   // No installer images for this release — skip

        // A release published while the pages are being read moves the others
        // down by one, so the next page can repeat an entry.
        bool known = false;
        for (const ReleaseInfo &r : std::as_const(_releases))
            if (r.version == tagName) { known = true; break; }
        if (known)
            continue;

        ReleaseInfo rel;
        rel.version     = tagName;
        rel.publishedAt = publishedAt;
        rel.isLts       = isLts;
        if (versionMatch.hasMatch()) {
            rel.verMajor = versionMatch.captured(1).toInt();
            rel.verMinor = versionMatch.captured(2).toInt();
            rel.verPatch = versionMatch.captured(3).toInt();
        }
        rel.assets      = assets;
        rel.isoAssets   = isoAssets;
        rel.netTarAssets = netTarAssets;
        _releases.append(rel);
    }

    qDebug() << "EveReleaseFetcher: parsed page" << _currentPage
             << "—" << entryCount << "entries," << _releases.size() << "with assets total";
    return entryCount;
}

// ── Property accessors ────────────────────────────────────────────────────────

bool EveReleaseFetcher::anyLtsRelease() const
{
    for (const ReleaseInfo &r : _releases)
        if (r.isLts) return true;
    return false;
}

bool EveReleaseFetcher::matchesFilter(const ReleaseInfo &r, bool anyLts) const
{
    if (_releaseFilter == QLatin1String("all"))
        return true;
    if (_releaseFilter == QLatin1String("nonLts"))
        return !r.isLts;
    // "lts". Should GitHub have no LTS release at all, list what there is
    // rather than nothing.
    return r.isLts || !anyLts;
}

QList<int> EveReleaseFetcher::filteredMajors() const
{
    const bool anyLts = anyLtsRelease();
    QList<int> majors;
    for (const ReleaseInfo &r : _releases) {
        if (r.verMajor >= 0 && matchesFilter(r, anyLts) && !majors.contains(r.verMajor))
            majors.append(r.verMajor);
    }
    std::sort(majors.begin(), majors.end(), std::greater<int>());
    return majors;
}

int EveReleaseFetcher::availableMajors() const
{
    return filteredMajors().size();
}

QStringList EveReleaseFetcher::versions() const
{
    const bool anyLts = anyLtsRelease();

    // The major versions that are listed: the newest maxMajors of those that
    // have a release of the wanted kind
    QList<int> majors = filteredMajors();
    if (_maxMajors > 0 && majors.size() > _maxMajors)
        majors = majors.mid(0, _maxMajors);

    QList<const ReleaseInfo *> picked;
    QList<const ReleaseInfo *> unnumbered;   // tags that are not X.Y.Z
    for (const ReleaseInfo &r : _releases) {
        if (!matchesFilter(r, anyLts))
            continue;
        if (r.verMajor < 0)
            unnumbered.append(&r);
        else if (majors.contains(r.verMajor))
            picked.append(&r);
    }

    // Of every release line (X.Y) keep the newest patch release only.
    //
    // "Newest" is decided by the patch number, not the publication date, so a
    // back-ported patch on an older line cannot shadow anything. With the same
    // patch number the LTS release wins (13.4.0-lts over 13.4.0).
    //
    // The newest patch is tracked per architecture: if the newest patch of a
    // line was published without (say) arm64 assets, the newest older patch
    // that does have them is listed as well, so no architecture loses access
    // to a line. In the normal case every architecture agrees and the line
    // contributes exactly one entry.
    if (!_showEarlierPatches) {
        // (major, minor) -> arch -> newest patch offering that arch
        QMap<QPair<int, int>, QHash<QString, const ReleaseInfo *>> lines;
        for (const ReleaseInfo *r : std::as_const(picked)) {
            QHash<QString, const ReleaseInfo *> &byArch = lines[qMakePair(r->verMajor, r->verMinor)];
            for (const AssetInfo &a : r->assets) {
                const ReleaseInfo *&best = byArch[a.arch];
                if (!best || r->verPatch > best->verPatch
                        || (r->verPatch == best->verPatch && r->isLts && !best->isLts))
                    best = r;
            }
        }
        picked.clear();
        for (const auto &byArch : std::as_const(lines))
            for (const ReleaseInfo *r : byArch)
                if (!picked.contains(r))
                    picked.append(r);
    }

    // Newest version first; of two with the same numbers the LTS one first
    std::sort(picked.begin(), picked.end(),
              [](const ReleaseInfo *a, const ReleaseInfo *b) {
                  if (a->verMajor != b->verMajor) return a->verMajor > b->verMajor;
                  if (a->verMinor != b->verMinor) return a->verMinor > b->verMinor;
                  if (a->verPatch != b->verPatch) return a->verPatch > b->verPatch;
                  if (a->isLts != b->isLts)       return a->isLts;
                  return a->publishedAt > b->publishedAt;
              });

    QStringList result;
    result.reserve(picked.size() + unnumbered.size());
    for (const ReleaseInfo *r : std::as_const(picked))
        result.append(r->version);
    // Releases whose tag is not a version number have no major version to
    // count: they are listed, last, only when every major version is.
    if (_maxMajors == 0) {
        for (const ReleaseInfo *r : std::as_const(unnumbered))
            result.append(r->version);
    }
    return result;
}

bool EveReleaseFetcher::isLtsVersion(const QString &version) const
{
    for (const ReleaseInfo &r : _releases) {
        if (r.version == version)
            return r.isLts;
    }
    return false;
}

// ── Cascading combo helpers ───────────────────────────────────────────────────

QStringList EveReleaseFetcher::archesForVersion(const QString &version) const
{
    QStringList result;
    for (const ReleaseInfo &r : _releases) {
        if (r.version != version) continue;
        for (const AssetInfo &a : r.assets)
            if (!result.contains(a.arch))
                result.append(a.arch);
        break;
    }
    return result;
}

QStringList EveReleaseFetcher::hypervisorsFor(const QString &version,
                                              const QString &arch) const
{
    QStringList result;
    for (const ReleaseInfo &r : _releases) {
        if (r.version != version) continue;
        for (const AssetInfo &a : r.assets)
            if (a.arch == arch && !result.contains(a.hypervisor))
                result.append(a.hypervisor);
        break;
    }
    return result;
}

QStringList EveReleaseFetcher::platformsFor(const QString &version,
                                            const QString &arch,
                                            const QString &hypervisor) const
{
    QStringList result;
    for (const ReleaseInfo &r : _releases) {
        if (r.version != version) continue;
        for (const AssetInfo &a : r.assets)
            if (a.arch == arch && a.hypervisor == hypervisor
                && !result.contains(a.platform))
                result.append(a.platform);
        break;
    }
    return result;
}

// ── Asset lookup ──────────────────────────────────────────────────────────────

const EveReleaseFetcher::AssetInfo *
EveReleaseFetcher::findAsset(const QString &version,
                             const QString &arch,
                             const QString &hypervisor,
                             const QString &platform) const
{
    for (const ReleaseInfo &r : _releases) {
        if (r.version != version) continue;
        for (const AssetInfo &a : r.assets)
            if (a.arch == arch && a.hypervisor == hypervisor && a.platform == platform)
                return &a;
        break;
    }
    return nullptr;
}

const EveReleaseFetcher::AssetInfo *
EveReleaseFetcher::findIsoAsset(const QString &version,
                                const QString &arch,
                                const QString &hypervisor,
                                const QString &platform) const
{
    for (const ReleaseInfo &r : _releases) {
        if (r.version != version) continue;
        for (const AssetInfo &a : r.isoAssets)
            if (a.arch == arch && a.hypervisor == hypervisor && a.platform == platform)
                return &a;
        break;
    }
    return nullptr;
}

const EveReleaseFetcher::AssetInfo *
EveReleaseFetcher::findNetTarAsset(const QString &version,
                                   const QString &arch,
                                   const QString &hypervisor,
                                   const QString &platform) const
{
    for (const ReleaseInfo &r : _releases) {
        if (r.version != version) continue;
        for (const AssetInfo &a : r.netTarAssets)
            if (a.arch == arch && a.hypervisor == hypervisor && a.platform == platform)
                return &a;
        break;
    }
    return nullptr;
}

QString EveReleaseFetcher::netTarDownloadUrl(const QString &version,
                                             const QString &arch,
                                             const QString &hypervisor,
                                             const QString &platform) const
{
    const AssetInfo *a = findNetTarAsset(version, arch, hypervisor, platform);
    return a ? a->downloadUrl : QString();
}

qint64 EveReleaseFetcher::netTarDownloadSize(const QString &version,
                                             const QString &arch,
                                             const QString &hypervisor,
                                             const QString &platform) const
{
    const AssetInfo *a = findNetTarAsset(version, arch, hypervisor, platform);
    return a ? a->size : 0;
}

QString EveReleaseFetcher::isoDownloadUrl(const QString &version,
                                          const QString &arch,
                                          const QString &hypervisor,
                                          const QString &platform) const
{
    const AssetInfo *a = findIsoAsset(version, arch, hypervisor, platform);
    return a ? a->downloadUrl : QString();
}

qint64 EveReleaseFetcher::isoDownloadSize(const QString &version,
                                          const QString &arch,
                                          const QString &hypervisor,
                                          const QString &platform) const
{
    const AssetInfo *a = findIsoAsset(version, arch, hypervisor, platform);
    return a ? a->size : 0;
}

QString EveReleaseFetcher::downloadUrl(const QString &version,
                                       const QString &arch,
                                       const QString &hypervisor,
                                       const QString &platform) const
{
    const AssetInfo *a = findAsset(version, arch, hypervisor, platform);
    return a ? a->downloadUrl : QString();
}

qint64 EveReleaseFetcher::downloadSize(const QString &version,
                                       const QString &arch,
                                       const QString &hypervisor,
                                       const QString &platform) const
{
    const AssetInfo *a = findAsset(version, arch, hypervisor, platform);
    return a ? a->size : 0;
}

bool EveReleaseFetcher::isIsoAsset(const QString &version,
                                   const QString &arch,
                                   const QString &hypervisor,
                                   const QString &platform) const
{
    const AssetInfo *a = findAsset(version, arch, hypervisor, platform);
    return a ? a->isIso : false;
}

bool EveReleaseFetcher::isCompressedAsset(const QString &version,
                                          const QString &arch,
                                          const QString &hypervisor,
                                          const QString &platform) const
{
    const AssetInfo *a = findAsset(version, arch, hypervisor, platform);
    return a ? a->isCompressed : false;
}

QString EveReleaseFetcher::assetFileName(const QString &version,
                                         const QString &arch,
                                         const QString &hypervisor,
                                         const QString &platform) const
{
    const AssetInfo *a = findAsset(version, arch, hypervisor, platform);
    return a ? QUrl(a->downloadUrl).fileName() : QString();
}
