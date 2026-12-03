/*
 * SPDX-License-Identifier: Apache-2.0
 * Copyright (C) 2025 ZEDEDA, Inc.
 *
 * EveReleaseFetcher — fetches EVE OS releases from the GitHub Releases API
 * and exposes version/arch/hypervisor/platform combinations to QML.
 *
 * Usage from QML:
 *   EveReleaseFetcher {
 *       id: fetcher
 *       Component.onCompleted: fetchReleases()
 *   }
 *   // bind version combo to fetcher.versions
 *   // query available options with archesForVersion(), hypervisorsFor(), platformsFor()
 *   // get the download URL with downloadUrl()
 */

#ifndef EVERELEASEFETCHER_H
#define EVERELEASEFETCHER_H

#include <QDateTime>
#include <QHash>
#include <QObject>
#include <QStringList>
#include <QUrl>
#include <QVariantMap>
#ifndef CLI_ONLY_BUILD
#include <QQmlEngine>
#endif

class EveReleaseFetcher : public QObject
{
    Q_OBJECT
#ifndef CLI_ONLY_BUILD
    QML_ELEMENT
#endif

    // ── Internal data structures ──────────────────────────────────────────
    struct AssetInfo {
        QString arch;
        QString hypervisor;
        QString platform;
        QString downloadUrl;
        qint64  size = 0;       // size of the asset as downloaded (compressed size if isCompressed)
        bool    isIso = false;  // true = .installer.iso, false = .installer.raw
        // true = the download is a compressed stream (.installer.raw.zst, or the
        // legacy gzip'd .installer.img), so `size` is NOT the size of the disk
        // image that ends up on the device.
        bool    isCompressed = false;
    };

    struct ReleaseInfo {
        QString          version;       // tag name, e.g. "17.0.1-lts"
        QDateTime        publishedAt;   // from GitHub published_at field
        bool             isLts = false; // true if the tag has the form X.Y.Z-lts
        // Parsed from the tag (X.Y.Z, with or without a suffix such as -lts);
        // -1 if the tag does not start with three numbers. X.Y is the release
        // "line"; the highest Z within a line is its newest patch release.
        int              verMajor = -1;
        int              verMinor = -1;
        int              verPatch = -1;
        QList<AssetInfo> assets;
        // The installer ISOs of the release, also for combinations whose
        // preferred asset (in `assets`) is a raw image. An ISO is what network
        // (PXE) installation needs.
        QList<AssetInfo> isoAssets;
        // The network boot archives (installer-net.tar): the installer ISO
        // together with boot loader files, for network (PXE) installation.
        QList<AssetInfo> netTarAssets;
    };

public:
    explicit EveReleaseFetcher(QObject *parent = nullptr);

    // ── Properties ────────────────────────────────────────────────────────

    /** True while a network fetch is in progress. */
    Q_PROPERTY(bool loading READ loading NOTIFY loadingChanged)
    bool loading() const { return _loading; }

    /** True if the last fetch attempt failed. */
    Q_PROPERTY(bool fetchFailed READ fetchFailed NOTIFY fetchFailedChanged)
    bool fetchFailed() const { return _fetchFailed; }

    /** Human-readable status ("Loading releases…", "Ready", or "Error: …"). */
    Q_PROPERTY(QString statusMessage READ statusMessage NOTIFY statusMessageChanged)
    QString statusMessage() const { return _statusMessage; }

    /**
     * The versions offered for download, newest version first. Which ones is
     * decided by releaseFilter, maxMajors and showEarlierPatches:
     *
     *  - only releases with at least one installer asset;
     *  - only the kinds of release that releaseFilter asks for;
     *  - only the newest maxMajors major versions among those;
     *  - of every release line (X.Y) only its newest patch release, unless
     *    showEarlierPatches is set. If that newest patch lacks an architecture
     *    that an older patch of the same line still offers, that older patch
     *    is listed too.
     *
     * With the defaults this is the newest patch of each LTS line of the five
     * newest major versions that have an LTS release.
     */
    Q_PROPERTY(QStringList versions READ versions NOTIFY releasesReady)
    QStringList versions() const;

    /**
     * Which kinds of release are listed: "lts" (default) for long-term
     * support releases (tag X.Y.Z-lts), "nonLts" for all others, "all" for
     * both. If GitHub has no LTS release at all, "lts" lists everything.
     */
    Q_PROPERTY(QString releaseFilter READ releaseFilter WRITE setReleaseFilter NOTIFY releaseFilterChanged)
    QString releaseFilter() const { return _releaseFilter; }
    void setReleaseFilter(const QString &v);

    /**
     * How many major versions (17, 16, ...) are listed, counted from the
     * newest one that has a release of the kind releaseFilter asks for.
     * 0 lists every major version. Default 5.
     */
    Q_PROPERTY(int maxMajors READ maxMajors WRITE setMaxMajors NOTIFY maxMajorsChanged)
    int maxMajors() const { return _maxMajors; }
    void setMaxMajors(int v);

    /**
     * When false (default) a release line (X.Y) is listed once, with its
     * newest patch release. When true every patch release is listed.
     */
    Q_PROPERTY(bool showEarlierPatches READ showEarlierPatches WRITE setShowEarlierPatches NOTIFY showEarlierPatchesChanged)
    bool showEarlierPatches() const { return _showEarlierPatches; }
    void setShowEarlierPatches(bool v);

    /**
     * How many major versions have a release of the kind releaseFilter asks
     * for, in the part of the release list that has been loaded.
     */
    Q_PROPERTY(int availableMajors READ availableMajors NOTIFY releasesReady)
    int availableMajors() const;

    /**
     * True while the size of a compressed image is being looked up (see
     * probeImageSize()). The lookup is one small request and normally takes
     * well under a second.
     */
    Q_PROPERTY(bool probingImageSize READ probingImageSize NOTIFY probingImageSizeChanged)
    bool probingImageSize() const { return !_pendingProbes.isEmpty(); }

    // ── Invokable queries ─────────────────────────────────────────────────

    /** Trigger an async fetch from the GitHub Releases API. */
    Q_INVOKABLE void fetchReleases();

    /** Returns true if the given version string is an LTS release. */
    Q_INVOKABLE bool isLtsVersion(const QString &version) const;

    /** Unique architectures available for the given version. */
    Q_INVOKABLE QStringList archesForVersion(const QString &version) const;

    /** Unique hypervisors available for version + arch. */
    Q_INVOKABLE QStringList hypervisorsFor(const QString &version,
                                           const QString &arch) const;

    /** Unique platforms available for version + arch + hypervisor. */
    Q_INVOKABLE QStringList platformsFor(const QString &version,
                                         const QString &arch,
                                         const QString &hypervisor) const;

    /** Download URL for the specified combination, or empty string if not found. */
    Q_INVOKABLE QString downloadUrl(const QString &version,
                                    const QString &arch,
                                    const QString &hypervisor,
                                    const QString &platform) const;

    /** File size in bytes for the specified combination, or 0 if not found. */
    Q_INVOKABLE qint64 downloadSize(const QString &version,
                                    const QString &arch,
                                    const QString &hypervisor,
                                    const QString &platform) const;

    /**
     * The installer ISO of this combination: its URL ("" if the release has
     * none) and its size. A release usually has both a raw image, which is
     * what gets written to a drive, and an ISO.
     */
    Q_INVOKABLE QString isoDownloadUrl(const QString &version,
                                       const QString &arch,
                                       const QString &hypervisor,
                                       const QString &platform) const;
    Q_INVOKABLE qint64 isoDownloadSize(const QString &version,
                                       const QString &arch,
                                       const QString &hypervisor,
                                       const QString &platform) const;

    /** The network boot archive (installer-net.tar) of this combination; "" / 0 if the release has none. */
    Q_INVOKABLE QString netTarDownloadUrl(const QString &version,
                                          const QString &arch,
                                          const QString &hypervisor,
                                          const QString &platform) const;
    Q_INVOKABLE qint64 netTarDownloadSize(const QString &version,
                                          const QString &arch,
                                          const QString &hypervisor,
                                          const QString &platform) const;

    /** Returns true if the asset for this combination is an ISO (not a raw image). */
    Q_INVOKABLE bool isIsoAsset(const QString &version,
                                const QString &arch,
                                const QString &hypervisor,
                                const QString &platform) const;

    /**
     * Returns true if the asset for this combination is downloaded compressed
     * (.installer.raw.zst or legacy .installer.img). For such assets
     * downloadSize() is the compressed size, and the size of the extracted
     * disk image is not known up front.
     */
    Q_INVOKABLE bool isCompressedAsset(const QString &version,
                                       const QString &arch,
                                       const QString &hypervisor,
                                       const QString &platform) const;

    /** File name of the asset for this combination (e.g. "amd64.k.generic.installer.raw.zst"). */
    Q_INVOKABLE QString assetFileName(const QString &version,
                                      const QString &arch,
                                      const QString &hypervisor,
                                      const QString &platform) const;

    /**
     * Look up how large a zstd-compressed image (.zst) is once decompressed,
     * i.e. how much space it needs on the drive. The release metadata only
     * gives the compressed download size; the real size is stored in the
     * first bytes of the file, so only those are fetched.
     *
     * Asynchronous: imageSizeKnown() is emitted when the size has been read.
     * Nothing is emitted if it cannot be determined (the size then stays
     * unknown, which the writer copes with). Does nothing for other URLs or
     * for a URL that was already looked up.
     */
    Q_INVOKABLE void probeImageSize(const QString &url);

    /** Decompressed size in bytes found by probeImageSize() for this URL, or 0 if not known. */
    Q_INVOKABLE qint64 imageSize(const QString &url) const;

    /**
     * Decompressed size announced in the header of a zstd frame, given the
     * first bytes of the file; 0 if the data is not a zstd frame or the frame
     * does not state its content size.
     */
    static qint64 zstdFrameContentSize(const QByteArray &head);

signals:
    void releasesReady();
    void probingImageSizeChanged();
    void imageSizeKnown(const QString &url, qint64 size);
    void loadingChanged();
    void fetchFailedChanged();
    void statusMessageChanged();
    void releaseFilterChanged();
    void maxMajorsChanged();
    void showEarlierPatchesChanged();
    void fetchFailed(const QString &message);
    /**
     * The first pages of the release list were read but a later one was not:
     * the newest releases are listed, older ones may be missing.
     */
    void fetchIncomplete(const QString &message);

private slots:
    void onFetchFinished(const QByteArray &data, const QUrl &url, const QUrl &effectiveUrl);
    void onFetchError(const QString &errorMessage, const QUrl &url);
    void onProbeFinished(const QByteArray &data, const QUrl &url, const QUrl &effectiveUrl);
    void onProbeError(const QString &errorMessage, const QUrl &url);

private:
    void finishProbe(const QUrl &url, qint64 size);

    void fetchPage(int page);
    void finishFetch();
    // True if the release list settings ask for more releases than the pages
    // loaded so far contain
    bool needsMorePages() const;
    void fetchMoreIfNeeded();
    // The releases of the kind releaseFilter asks for
    bool matchesFilter(const ReleaseInfo &r, bool anyLts) const;
    bool anyLtsRelease() const;
    QList<int> filteredMajors() const;   // newest first
    int  parseReleases(const QByteArray &json);  // returns raw JSON entry count
    void setLoading(bool v);
    void setFetchFailed(bool v);
    void setStatusMessage(const QString &msg);

    const AssetInfo *findAsset(const QString &version,
                               const QString &arch,
                               const QString &hypervisor,
                               const QString &platform) const;
    const AssetInfo *findIsoAsset(const QString &version,
                                  const QString &arch,
                                  const QString &hypervisor,
                                  const QString &platform) const;
    const AssetInfo *findNetTarAsset(const QString &version,
                                     const QString &arch,
                                     const QString &hypervisor,
                                     const QString &platform) const;

    QList<ReleaseInfo> _releases;
    QHash<QString, qint64> _imageSizes;    // asset URL -> decompressed size, once probed
    QHash<QUrl, QString>   _pendingProbes; // request URL -> asset URL as given by the caller
    bool    _loading     = false;
    bool    _fetchFailed = false;
    QString _releaseFilter = QStringLiteral("lts");
    int     _maxMajors   = 5;
    bool    _showEarlierPatches = false;
    QString _statusMessage;
    int     _currentPage = 0;
    // The last page GitHub returned was not full: there are no more releases
    bool    _exhausted   = false;
    static constexpr int PER_PAGE  = 100;  // GitHub's maximum
    // Always read: the newest 300 releases. That covers every LTS line that is
    // still maintained and several years of other releases.
    static constexpr int MIN_PAGES = 3;
    // Read further pages only when the release list settings ask for more
    // major versions than those hold. The limit bounds the number of requests
    // (GitHub allows 60 per hour without an account).
    static constexpr int MAX_PAGES = 8;
};

#endif // EVERELEASEFETCHER_H
