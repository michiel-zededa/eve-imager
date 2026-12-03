/*
 * SPDX-License-Identifier: Apache-2.0
 * Copyright (C) 2025 ZEDEDA, Inc.
 *
 * Step 0 — EVE OS version / image selection.
 *
 * Phase 2: live GitHub releases via EveReleaseFetcher with cascading combos.
 */

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import "../qmlcomponents"

import RpiImager

WizardStepBase {
    id: root

    required property ImageWriter imageWriter
    required property var wizardContainer

    title: qsTr("Select EVE-OS image")
    subtitle: qsTr("Choose a release to download, or select an image file you already have.")

    showBackButton: false
    showNextButton: true
    nextButtonEnabled: {
        if (tabBar.currentIndex === 0) {
            return versionCombo.currentIndex >= 0
                   && archCombo.currentIndex >= 0
                   && hvCombo.currentIndex >= 0
                   && platformCombo.currentIndex >= 0
                   && !noAssetWarning.visible
                   && !releaseFetcher.loading
                   // Wait for the image size lookup (one small request), so the
                   // next steps can check that the drive is large enough.
                   && !releaseFetcher.probingImageSize
        } else {
            return localPathField.text.length > 0
        }
    }

    // ── EveReleaseFetcher instance ─────────────────────────────────────────
    EveReleaseFetcher {
        id: releaseFetcher

        // The real (decompressed) size of the selected compressed image has
        // been read from the file's header.
        onImageSizeKnown: function(url, size) {
            if (url === root.wizardContainer.eveDownloadUrl) {
                root.wizardContainer.eveImageSize = size
            }
        }

        onReleasesReady: {
            // The list is filled here, not through a binding: the version
            // chosen earlier can only be selected once the box has the new
            // list, and a binding gives no say over which happens first.
            //
            // Show the version that was chosen earlier, if it is still listed:
            // after the first load, and after the list settings (Advanced)
            // changed what is listed. Otherwise the newest version.
            var savedVersion = root.wizardContainer.eveVersion
            root.versionModel = releaseFetcher.versions
            var idx = savedVersion.length > 0 ? root.versionModel.indexOf(savedVersion) : -1
            if (idx < 0)
                idx = root.versionModel.length > 0 ? 0 : -1
            versionCombo.currentIndex = idx
            // The index may be the same while the version behind it is not
            root._refreshArchModel()
        }

        onLoadingChanged: {
            if (releaseFetcher.loading)
                root.fetchError = ""
        }

        onFetchFailed: function(msg) {
            root.fetchError = qsTr("Could not load releases: %1").arg(msg)
        }

        onFetchIncomplete: function(msg) {
            root.fetchError = qsTr("Only the newest releases are listed: the rest of the list could not be loaded (%1).").arg(msg)
        }
    }

    // Message shown when the release list could not be loaded
    property string fetchError: ""

    // ── Which releases are listed (Advanced) ───────────────────────────────
    // The choices are kept in the app settings. The step is created again
    // each time it is opened, so they are read back in Component.onCompleted.
    readonly property var majorsChoices: [3, 5, 10, 0]      // 0: every major version

    function _setReleaseFilter(value) {
        releaseFetcher.releaseFilter = value
        root.imageWriter.setSetting("eveReleaseFilter", value)
    }

    function _setMaxMajors(count) {
        releaseFetcher.maxMajors = count
        root.imageWriter.setSetting("eveMaxMajors", String(count))
    }

    function _setShowEarlierPatches(on) {
        releaseFetcher.showEarlierPatches = on
        root.imageWriter.setSetting("eveShowEarlierPatches", on)
    }

    function _loadListSettings() {
        var filter = root.imageWriter.getStringSetting("eveReleaseFilter")
        if (filter === "lts" || filter === "nonLts" || filter === "all")
            releaseFetcher.releaseFilter = filter
        var count = parseInt(root.imageWriter.getStringSetting("eveMaxMajors"))
        if (!isNaN(count) && root.majorsChoices.indexOf(count) >= 0)
            releaseFetcher.maxMajors = count
        releaseFetcher.showEarlierPatches = root.imageWriter.getBoolSetting("eveShowEarlierPatches")
    }

    // One line for the closed Advanced section
    function _listSummary() {
        var kind = releaseFetcher.releaseFilter === "all" ? qsTr("LTS and non-LTS releases")
                 : releaseFetcher.releaseFilter === "nonLts" ? qsTr("Non-LTS releases")
                 : qsTr("LTS releases")
        var count = releaseFetcher.maxMajors === 0 ? qsTr("all major versions")
                  : qsTr("%1 major versions").arg(releaseFetcher.maxMajors)
        return kind + " · " + count
    }

    // ── Cascading model arrays ─────────────────────────────────────────────
    property var versionModel: []        // set in onReleasesReady
    property var archModel: []
    property var hvModel: []
    property var platformModel: []       // what the Platform list shows
    // One entry per line of platformModel: { label, platform, hardware }.
    // Most lines are a platform of the release. The OnLogic FR201 lines are
    // the generic arm64 image plus a change to its boot files, which is made
    // after writing (hardware: "fr201" | "fr201-nvme").
    property var platformChoices: []

    function _choice() {
        var i = platformCombo.currentIndex
        return (i >= 0 && i < root.platformChoices.length) ? root.platformChoices[i] : null
    }

    // The FR201 boot files are in EVE-OS 14.5 and later
    function _hasFr201Files(version) {
        var m = /^(\d+)\.(\d+)/.exec(version)
        if (!m) return false
        var major = parseInt(m[1]), minor = parseInt(m[2])
        return major > 14 || (major === 14 && minor >= 5)
    }

    function _setHardware(hw) {
        if (root.wizardContainer.eveConfig.hardware === hw) return
        var c = Object.assign({}, root.wizardContainer.eveConfig)
        c.hardware = hw
        root.wizardContainer.eveConfig = c
    }

    function _refreshArchModel() {
        var v = versionCombo.currentIndex >= 0 ? root.versionModel[versionCombo.currentIndex] : ""
        root.archModel = v.length > 0 ? releaseFetcher.archesForVersion(v) : []
        // Preserve prior selection if still available
        var savedArch = root.wizardContainer.eveArch
        var idx = root.archModel.indexOf(savedArch)
        archCombo.currentIndex = (idx >= 0) ? idx : (root.archModel.length > 0 ? 0 : -1)
        root._refreshHvModel()
    }

    function _refreshHvModel() {
        var v = versionCombo.currentIndex >= 0 ? root.versionModel[versionCombo.currentIndex] : ""
        var a = archCombo.currentIndex >= 0 ? root.archModel[archCombo.currentIndex] : ""
        root.hvModel = (v.length > 0 && a.length > 0) ? releaseFetcher.hypervisorsFor(v, a) : []
        var savedHv = root.wizardContainer.eveHypervisor
        var idx = root.hvModel.indexOf(savedHv)
        hvCombo.currentIndex = (idx >= 0) ? idx : (root.hvModel.length > 0 ? 0 : -1)
        root._refreshPlatformModel()
    }

    function _refreshPlatformModel() {
        var v = versionCombo.currentIndex >= 0 ? root.versionModel[versionCombo.currentIndex] : ""
        var a = archCombo.currentIndex >= 0 ? root.archModel[archCombo.currentIndex] : ""
        var h = hvCombo.currentIndex >= 0 ? root.hvModel[hvCombo.currentIndex] : ""
        // Read the earlier choice first: filling the list below can already
        // move the selection, which writes it back
        var savedPlatform = root.wizardContainer.evePlatform
        var savedHardware = root.wizardContainer.eveConfig.hardware || ""
        var platforms = (v.length > 0 && a.length > 0 && h.length > 0)
                        ? releaseFetcher.platformsFor(v, a, h) : []
        var choices = []
        for (var i = 0; i < platforms.length; i++) {
            choices.push({ label: platforms[i], platform: platforms[i], hardware: "" })
            // EVE-OS supports the FR201 with KVM only. The boot files are
            // changed after writing, which only works for RAW images.
            if (platforms[i] === "generic" && a === "arm64" && h === "kvm" && root._hasFr201Files(v)
                    && !releaseFetcher.isIsoAsset(v, a, h, "generic")) {
                choices.push({ label: qsTr("OnLogic FR201"), platform: "generic", hardware: "fr201" })
                choices.push({ label: qsTr("OnLogic FR201 without eMMC"), platform: "generic", hardware: "fr201-nvme" })
            }
        }
        root.platformChoices = choices
        root.platformModel = choices.map(function(c) { return c.label })
        var idx = -1
        for (var j = 0; j < choices.length && idx < 0; j++)
            if (choices[j].platform === savedPlatform && choices[j].hardware === savedHardware)
                idx = j
        if (idx < 0)
            idx = platforms.indexOf(savedPlatform) >= 0
                  ? choices.map(function(c) { return c.label }).indexOf(savedPlatform) : -1
        platformCombo.currentIndex = (idx >= 0) ? idx : (choices.length > 0 ? 0 : -1)
        // Keep the wizard state up to date so the Writing step sees fresh values
        root._scheduleSync()
    }

    // The selection is written to the wizard once the lists have settled, not
    // at every step in between. While a list is being filled (the step is
    // opened again, or the releases are reloaded) the boxes pass through
    // "first entry" states; written back at once, those replaced the earlier
    // choice before it could be restored, so going back to this step lost the
    // version, architecture and platform that had been chosen.
    function _scheduleSync() {
        Qt.callLater(root._syncWizardDownloadState)
    }

    function _syncWizardDownloadState() {
        var v = versionCombo.currentIndex >= 0 ? root.versionModel[versionCombo.currentIndex] : ""
        var a = archCombo.currentIndex >= 0 ? root.archModel[archCombo.currentIndex] : ""
        var h = hvCombo.currentIndex >= 0 ? root.hvModel[hvCombo.currentIndex] : ""
        // The lists describe the release's preferred image. If its ISO had
        // been chosen for saving, that choice ends here: pick the destination again.
        if (root.wizardContainer.saveVariant.length > 0) {
            root.wizardContainer.saveVariant = ""
            root.wizardContainer.eveRawSelection = null
            root.wizardContainer.saveFilePath = ""
            root.wizardContainer.selectedStorageName = ""
            root.imageWriter.setDst("")
        }
        var choice = root._choice()
        var p = choice ? choice.platform : ""
        root._setHardware(choice ? choice.hardware : "")
        root.wizardContainer.eveVersion      = v
        root.wizardContainer.eveArch         = a
        root.wizardContainer.eveHypervisor   = h
        root.wizardContainer.evePlatform     = p
        var hasAll = v.length > 0 && a.length > 0 && h.length > 0 && p.length > 0
        root.wizardContainer.eveDownloadUrl  = hasAll ? releaseFetcher.downloadUrl(v, a, h, p) : ""
        root.wizardContainer.eveDownloadSize = hasAll ? releaseFetcher.downloadSize(v, a, h, p) : 0
        root.wizardContainer.eveIsCompressedImage = hasAll ? releaseFetcher.isCompressedAsset(v, a, h, p) : false
        root.wizardContainer.eveIsIsoImage   = hasAll ? releaseFetcher.isIsoAsset(v, a, h, p) : false
        // The release's installer ISO, offered for saving next to the raw image
        var hasOtherIso = hasAll && !root.wizardContainer.eveIsIsoImage
        root.wizardContainer.eveIsoUrl       = hasOtherIso ? releaseFetcher.isoDownloadUrl(v, a, h, p) : ""
        root.wizardContainer.eveIsoSize      = hasOtherIso ? releaseFetcher.isoDownloadSize(v, a, h, p) : 0
        root.wizardContainer.eveNetTarUrl    = hasAll ? releaseFetcher.netTarDownloadUrl(v, a, h, p) : ""
        root.wizardContainer.eveNetTarSize   = hasAll ? releaseFetcher.netTarDownloadSize(v, a, h, p) : 0
        // Size the image takes on the drive. For uncompressed assets that is
        // the download size. For compressed ones it has to be read from the
        // file itself: use the value if we already have it and (re)start the
        // lookup otherwise - onImageSizeKnown fills it in when it arrives.
        if (!hasAll) {
            root.wizardContainer.eveImageSize = 0
        } else if (root.wizardContainer.eveIsCompressedImage) {
            root.wizardContainer.eveImageSize = releaseFetcher.imageSize(root.wizardContainer.eveDownloadUrl)
            releaseFetcher.probeImageSize(root.wizardContainer.eveDownloadUrl)
        } else {
            root.wizardContainer.eveImageSize = root.wizardContainer.eveDownloadSize
        }
        root.wizardContainer.selectedOsName  = !hasAll ? ""
            : choice.hardware.length > 0
              ? qsTr("EVE-OS %1 · %2/%3/%4 for %5").arg(v).arg(a).arg(h).arg(p).arg(choice.label)
              : qsTr("EVE-OS %1 · %2/%3/%4").arg(v).arg(a).arg(h).arg(p)
    }

    // ── Content ────────────────────────────────────────────────────────────
    content: [
        ColumnLayout {
            anchors.fill: parent
            spacing: 0

            // Tab selector pinned to top
            TabBar {
                id: tabBar
                Layout.fillWidth: true
                spacing: Style.spacingTiny
                // A hairline under the tabs; the selected tab draws its accent
                // underline on top of it
                background: Item {
                    Rectangle {
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.bottom: parent.bottom
                        height: 1
                        color: Style.border
                    }
                }

                ImTabButton { text: qsTr("Download release") }
                ImTabButton { text: qsTr("Use local image file") }
            }

            // Tab pages
            StackLayout {
                id: tabPages
                currentIndex: tabBar.currentIndex
                Layout.fillWidth: true
                Layout.fillHeight: true

                // ── Download pane ─────────────────────────────────────────
                // Scrolls when the Advanced section is open in a small window
                Flickable {
                    id: downloadFlickable
                    contentWidth: width
                    contentHeight: downloadColumn.implicitHeight + Style.spacingSmall
                    clip: true
                    boundsBehavior: Flickable.StopAtBounds
                    ScrollBar.vertical: ImScrollBar { policy: ScrollBar.AsNeeded }

                    // Set when the Advanced section is opened: scroll to it
                    // once the pane has grown
                    property bool revealAdvanced: false
                    onContentHeightChanged: {
                        if (!revealAdvanced) return
                        revealAdvanced = false
                        var room = contentHeight - height
                        if (room > 0)
                            contentY = Math.min(room, advancedSection.y)
                    }

                ColumnLayout {
                    id: downloadColumn
                    // Leave room for the scroll bar when there is one
                    width: parent.width - (downloadFlickable.contentHeight > downloadFlickable.height ? Style.scrollBarWidth + Style.spacingXSmall : 0)
                    spacing: Style.spacingSmallPlus

                    Item { implicitHeight: Style.spacingXSmall }

                    // Loading / error banner
                    ImBanner {
                        id: statusBanner
                        Layout.fillWidth: true
                        kind: !releaseFetcher.loading && root.fetchError.length > 0 ? "warn" : "info"
                        busy: releaseFetcher.loading
                        text: releaseFetcher.loading ? releaseFetcher.statusMessage : root.fetchError
                        visible: releaseFetcher.loading || root.fetchError.length > 0
                    }

                    ImCard {
                        id: selectionCard
                        Layout.fillWidth: true
                        padding: 0
                        spacing: 0

                        // The four selectors, two per row, label above control
                        GridLayout {
                            Layout.fillWidth: true
                            Layout.margins: Style.cardPadding
                            columns: 2
                            columnSpacing: Style.spacingLarge
                            rowSpacing: Style.spacingMedium
                            uniformCellWidths: true

                            ColumnLayout {
                                Layout.fillWidth: true
                                spacing: Style.scaled(6)
                                RowLayout {
                                    spacing: Style.spacingTiny
                                    // The same height with and without the LTS pill,
                                    // as the label of the box next to it
                                    Layout.preferredHeight: Style.scaled(24)
                                    WizardFormLabel {
                                        text: qsTr("Version")
                                        font.weight: Style.fontWeightMedium
                                    }
                                    ImPill {
                                        kind: "ok"
                                        text: qsTr("LTS")
                                        visible: versionCombo.currentIndex >= 0
                                                 && versionCombo.currentText.indexOf("-lts") >= 0
                                    }
                                    Item { Layout.fillWidth: true }
                                }
                                ImComboBox {
                                    id: versionCombo
                                    Layout.fillWidth: true
                                    model: root.versionModel
                                    enabled: !releaseFetcher.loading && count > 0
                                    displayText: currentIndex >= 0 ? currentText : qsTr("Select version…")
                                    Accessible.name: qsTr("Version")
                                    onCurrentIndexChanged: root._refreshArchModel()
                                }
                            }

                            ColumnLayout {
                                Layout.fillWidth: true
                                spacing: Style.scaled(6)
                                WizardFormLabel {
                                    text: qsTr("Architecture")
                                    font.weight: Style.fontWeightMedium
                                    Layout.preferredHeight: Style.scaled(24)
                                    verticalAlignment: Text.AlignVCenter
                                }
                                ImComboBox {
                                    id: archCombo
                                    Layout.fillWidth: true
                                    model: root.archModel
                                    enabled: !releaseFetcher.loading && count > 0
                                    displayText: currentIndex >= 0 ? currentText : qsTr("—")
                                    Accessible.name: qsTr("Architecture")
                                    onCurrentIndexChanged: root._refreshHvModel()
                                }
                            }

                            ColumnLayout {
                                Layout.fillWidth: true
                                spacing: Style.scaled(6)
                                WizardFormLabel {
                                    text: qsTr("Hypervisor")
                                    font.weight: Style.fontWeightMedium
                                }
                                ImComboBox {
                                    id: hvCombo
                                    Layout.fillWidth: true
                                    model: root.hvModel
                                    enabled: !releaseFetcher.loading && count > 0
                                    displayText: currentIndex >= 0 ? currentText : qsTr("—")
                                    Accessible.name: qsTr("Hypervisor")
                                    onCurrentIndexChanged: root._refreshPlatformModel()
                                }
                            }

                            ColumnLayout {
                                Layout.fillWidth: true
                                spacing: Style.scaled(6)
                                WizardFormLabel {
                                    text: qsTr("Platform")
                                    font.weight: Style.fontWeightMedium
                                }
                                ImComboBox {
                                    id: platformCombo
                                    Layout.fillWidth: true
                                    model: root.platformModel
                                    enabled: !releaseFetcher.loading && count > 0
                                    displayText: currentIndex >= 0 ? currentText : qsTr("—")
                                    Accessible.name: qsTr("Platform")
                                    onCurrentIndexChanged: root._scheduleSync()
                                }
                            }
                        }

                        // Card footer: what will be downloaded
                        Rectangle {
                            Layout.fillWidth: true
                            implicitHeight: 1
                            color: Style.border
                            visible: assetPreview.visible
                        }

                        RowLayout {
                            id: assetPreview
                            Layout.fillWidth: true
                            Layout.leftMargin: Style.cardPadding
                            Layout.rightMargin: Style.cardPadding
                            Layout.topMargin: Style.spacingSmallPlus
                            Layout.bottomMargin: Style.spacingSmallPlus
                            spacing: Style.spacingSmallPlus
                            visible: !releaseFetcher.loading
                                     && versionCombo.currentIndex >= 0
                                     && archCombo.currentIndex >= 0
                                     && hvCombo.currentIndex >= 0
                                     && platformCombo.currentIndex >= 0
                                     && root.platformModel.length > 0

                            readonly property string v: visible ? (root.versionModel[versionCombo.currentIndex] || "") : ""
                            readonly property string a: visible ? (root.archModel[archCombo.currentIndex] || "") : ""
                            readonly property string h: visible ? (root.hvModel[hvCombo.currentIndex] || "") : ""
                            readonly property var choice: visible ? root._choice() : null
                            readonly property string p: choice ? choice.platform : ""

                            Rectangle {
                                implicitWidth: Style.scaled(36)
                                implicitHeight: Style.scaled(36)
                                radius: Style.controlBorderRadius
                                color: Style.accentSoft
                                ImIcon {
                                    anchors.centerIn: parent
                                    name: "download"
                                    color: Style.accentText
                                    size: Style.scaled(18)
                                }
                            }

                            ColumnLayout {
                                Layout.fillWidth: true
                                spacing: Style.spacingXXSmall

                                Text {
                                    id: assetLabel
                                    Layout.fillWidth: true
                                    // Show the real asset name: it may be compressed
                                    // (.installer.raw.zst) rather than a plain .raw.
                                    text: {
                                        if (!assetPreview.visible) return ""
                                        var fileName = releaseFetcher.assetFileName(assetPreview.v, assetPreview.a, assetPreview.h, assetPreview.p)
                                        if (fileName.length === 0) {
                                            var ext = releaseFetcher.isIsoAsset(assetPreview.v, assetPreview.a, assetPreview.h, assetPreview.p)
                                                      ? "installer.iso" : "installer.raw"
                                            fileName = assetPreview.a + "." + assetPreview.h + "." + assetPreview.p + "." + ext
                                        }
                                        return fileName
                                    }
                                    font.family: Style.fontFamilyMono
                                    font.pointSize: Style.fontSizeDescription
                                    color: Style.text
                                    elide: Text.ElideMiddle
                                    Accessible.name: qsTr("Will download: %1").arg(text)
                                }
                                Text {
                                    Layout.fillWidth: true
                                    text: {
                                        if (!assetPreview.visible) return ""
                                        var sz = releaseFetcher.downloadSize(assetPreview.v, assetPreview.a, assetPreview.h, assetPreview.p)
                                        var t = sz > 0 ? qsTr("%1 GB download").arg((sz / (1024*1024*1024)).toFixed(2))
                                                       : qsTr("Download")
                                        // The FR201 lines use the generic image: say what is done to it
                                        if (assetPreview.choice && assetPreview.choice.hardware === "fr201")
                                            t += " · " + qsTr("set up for the FR201")
                                        else if (assetPreview.choice && assetPreview.choice.hardware === "fr201-nvme")
                                            t += " · " + qsTr("set up for the FR201 without eMMC")
                                        return t
                                    }
                                    font.family: Style.fontFamily
                                    font.pointSize: Style.fontSizeDescription
                                    color: Style.muted
                                    elide: Text.ElideRight
                                }
                            }

                            // Compressed images unpack to much more than the
                            // download: say how large a drive is needed.
                            ImPill {
                                kind: "info"
                                visible: text.length > 0
                                text: {
                                    var onDrive = root.wizardContainer.eveImageSize
                                    if (root.wizardContainer.eveIsCompressedImage && onDrive > 0)
                                        return qsTr("Needs a drive of at least %1").arg(root.imageWriter.formatSize(onDrive))
                                    if (releaseFetcher.probingImageSize)
                                        return qsTr("Checking the image size…")
                                    return ""
                                }
                            }
                        }
                    }

                    // No-asset warning
                    ImBanner {
                        id: noAssetWarning
                        Layout.fillWidth: true
                        kind: "err"
                        text: qsTr("No installer images found for this combination.")
                        visible: !releaseFetcher.loading
                                 && versionCombo.currentIndex >= 0
                                 && root.platformModel.length === 0
                    }

                    // ISO warning — config customization not supported for ISO assets
                    ImBanner {
                        id: isoWarning
                        Layout.fillWidth: true
                        kind: "warn"
                        text: qsTr("This combination is only available as an ISO image. "
                                   + "It will be written to USB as a bootable installer, "
                                   + "but custom configuration (controller URL, network settings) "
                                   + "cannot be applied to ISO images.")
                        visible: assetPreview.visible
                                 && releaseFetcher.isIsoAsset(assetPreview.v, assetPreview.a, assetPreview.h, assetPreview.p)
                    }

                    // ── Advanced: which releases the Version list offers ──
                    ImSection {
                        id: advancedSection
                        Layout.fillWidth: true
                        title: qsTr("Advanced")
                        summary: root._listSummary()
                        // Bring the opened section into view; the pane has
                        // its new height only after the layout has run
                        onExpandedChanged: downloadFlickable.revealAdvanced = expanded

                        GridLayout {
                            Layout.fillWidth: true
                            columns: 2
                            columnSpacing: Style.spacingLarge
                            rowSpacing: Style.spacingMedium

                            ColumnLayout {
                                Layout.fillWidth: true
                                Layout.preferredWidth: 100      // equal columns
                                Layout.alignment: Qt.AlignTop
                                spacing: Style.scaled(6)
                                WizardFormLabel {
                                    text: qsTr("Releases listed")
                                    font.weight: Style.fontWeightMedium
                                    Layout.fillWidth: true      // lets the column take its half
                                }
                                ImSegmented {
                                    accessibleName: qsTr("Releases listed")
                                    options: [
                                        { value: "lts",    label: qsTr("LTS") },
                                        { value: "nonLts", label: qsTr("Non-LTS") },
                                        { value: "all",    label: qsTr("Both") }
                                    ]
                                    value: releaseFetcher.releaseFilter
                                    onSelected: function(value) { root._setReleaseFilter(value) }
                                }
                            }

                            ColumnLayout {
                                Layout.fillWidth: true
                                Layout.preferredWidth: 100
                                Layout.alignment: Qt.AlignTop
                                spacing: Style.scaled(6)
                                WizardFormLabel {
                                    text: qsTr("Major versions listed")
                                    font.weight: Style.fontWeightMedium
                                    Layout.fillWidth: true      // lets the column take its half
                                }
                                ImComboBox {
                                    id: majorsCombo
                                    Layout.fillWidth: true
                                    model: root.majorsChoices.map(function(n) {
                                        return n === 0 ? qsTr("All") : qsTr("The newest %1").arg(n)
                                    })
                                    currentIndex: Math.max(0, root.majorsChoices.indexOf(releaseFetcher.maxMajors))
                                    Accessible.name: qsTr("Major versions listed")
                                    onActivated: function(index) { root._setMaxMajors(root.majorsChoices[index]) }
                                }
                            }
                        }

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: Style.spacingSmallPlus
                            ColumnLayout {
                                Layout.fillWidth: true
                                spacing: Style.spacingXXSmall
                                Text {
                                    text: qsTr("List earlier patch releases")
                                    font.family: Style.fontFamily
                                    font.pointSize: Style.fontSizeFormLabel
                                    color: Style.text
                                    Layout.fillWidth: true
                                }
                                Text {
                                    text: qsTr("Off: each release line, such as 16.0, is listed once, with its newest patch.")
                                    font.family: Style.fontFamily
                                    font.pointSize: Style.fontSizeDescription
                                    color: Style.muted
                                    wrapMode: Text.WordWrap
                                    Layout.fillWidth: true
                                }
                            }
                            ImSwitch {
                                accessibleName: qsTr("List earlier patch releases")
                                checked: releaseFetcher.showEarlierPatches
                                onToggled: root._setShowEarlierPatches(checked)
                            }
                        }

                        // What the choices come to. Asking for more major
                        // versions than exist must not look like a fault.
                        Text {
                            Layout.fillWidth: true
                            visible: !releaseFetcher.loading && releaseFetcher.versions.length > 0
                            text: {
                                var n = releaseFetcher.versions.length
                                var t = n === 1 ? qsTr("1 version is listed, the newest first.")
                                                : qsTr("%1 versions are listed, the newest first.").arg(n)
                                var have = releaseFetcher.availableMajors
                                var want = releaseFetcher.maxMajors
                                if (want > 0 && have < want)
                                    t += " " + (releaseFetcher.releaseFilter === "lts"
                                        ? qsTr("Only %1 major versions have an LTS release with an installer image.").arg(have)
                                        : releaseFetcher.releaseFilter === "nonLts"
                                          ? qsTr("Only %1 major versions have a non-LTS release with an installer image.").arg(have)
                                          : qsTr("Only %1 major versions have a release with an installer image.").arg(have))
                                return t
                            }
                            font.family: Style.fontFamily
                            font.pointSize: Style.fontSizeDescription
                            color: Style.muted
                            wrapMode: Text.WordWrap
                        }
                    }

                }
                } // Download pane

                // ── Local image pane ──────────────────────────────────────
                ColumnLayout {
                    spacing: Style.spacingSmallPlus

                    Item { implicitHeight: Style.spacingXSmall }

                    ImCard {
                        Layout.fillWidth: true
                        spacing: Style.spacingSmall

                        WizardFormLabel {
                            text: qsTr("Image file")
                            font.weight: Style.fontWeightMedium
                        }

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: Style.spacingSmall

                            ImTextField {
                                id: localPathField
                                Layout.fillWidth: true
                                placeholderText: qsTr("Path to a .raw, .raw.zst or .iso image file…")
                                readOnly: true
                                text: root.wizardContainer.eveLocalImagePath
                            }

                            ImButton {
                                text: qsTr("Browse…")
                                onClicked: localFilePicker.open()
                            }
                        }

                        WizardDescriptionText {
                            text: qsTr("Select an EVE-OS installer image you already have: a raw image (.raw, .img, .raw.zst) "
                                       + "or an installer ISO (.iso). This is also how you write an image saved earlier with this app.")
                            Layout.fillWidth: true
                            wrapMode: Text.WordWrap
                        }
                    }

                    Item { Layout.fillHeight: true }
                } // Local image pane
            } // StackLayout
        } // ColumnLayout (content root)
    ] // content:

    // File dialog — lives outside content[] so it's not clipped by the content area
    ImFileDialog {
        id: localFilePicker
        parent: Overlay.overlay
        anchors.centerIn: parent
        title: qsTr("Select EVE-OS installer image")
        nameFilters: ["EVE-OS installer images (*.raw *.img *.raw.zst *.iso)", "Raw disk images (*.raw *.img *.raw.zst)", "ISO images (*.iso)", "All files (*)"]
        onAccepted: {
            var path = selectedFile.toString().replace(/^(file:\/{2,3})/, "")
            root.wizardContainer.eveLocalImagePath = path
            root.wizardContainer.useLocalImage = true
            root.wizardContainer.eveIsIsoImage = path.toLowerCase().endsWith(".iso")
            root.wizardContainer.selectedOsName = qsTr("Local image: %1").arg(path.split("/").pop())
        }
    }

    Component.onCompleted: {
        // The version that was chosen earlier is selected again when the
        // list arrives (onReleasesReady)
        root._loadListSettings()
        releaseFetcher.fetchReleases()
    }

    // Sync wizard state when Next is clicked — state is already kept live by
    // _syncWizardDownloadState(), so this just sets the tab-dependent flags.
    function syncState() {
        if (tabBar.currentIndex === 0) {
            root.wizardContainer.useLocalImage = false
            root._syncWizardDownloadState()
        } else {
            root.wizardContainer.useLocalImage   = true
            root._setHardware("")   // the hardware choice belongs to the Platform list
            root.wizardContainer.eveDownloadUrl  = ""
            root.wizardContainer.eveDownloadSize = 0
            root.wizardContainer.eveIsCompressedImage = false
            root.wizardContainer.eveImageSize = 0   // local files are sized by the writer itself
            root.wizardContainer.eveIsoUrl = ""
            root.wizardContainer.eveIsoSize = 0
            root.wizardContainer.eveNetTarUrl = ""
            root.wizardContainer.eveNetTarSize = 0
            root.wizardContainer.eveIsIsoImage = root.wizardContainer.eveLocalImagePath.toLowerCase().endsWith(".iso")
            root.wizardContainer.selectedOsName  = root.wizardContainer.eveLocalImagePath.length > 0
                ? qsTr("Local image: %1").arg(root.wizardContainer.eveLocalImagePath.split("/").pop())
                : ""
        }
    }
}
