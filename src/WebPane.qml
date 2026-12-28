import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts
import QtWebEngine

// The Chromium view WhatsApp Web runs in. Everything native (theme, shortcuts,
// notifications, downloads, link routing) is around it; this file is the only
// one that needs QtWebEngine, and the window test never loads it.
Item {
    id: pane

    readonly property string pageTitle: pane.view ? pane.view.title : ""
    readonly property bool loading: pane.view ? pane.view.loading : false
    readonly property int loadProgress: pane.view ? pane.view.loadProgress : 0
    readonly property bool failed: failure.length > 0
    property bool loadedOnce: false
    property string failure: ""
    property var profile: null
    property var view: null

    // The window takes the real full screen while a video or a photo is open,
    // and gives the screen back when the page is done with it.
    signal fullScreenRequested(bool on)
    // A notification was clicked: bring the window forward before the page
    // opens the conversation.
    signal activated()

    property int notificationSeq: 0
    property var liveNotifications: ({})
    // Set by --compose, applied once the page has drawn its first frame.
    property bool composerPending: false
    // Session state: ask for the phone once when WhatsApp is logged out, and
    // say once when a connection has been failing for a while.
    property bool linkNotified: false
    property bool offlineNotified: false
    property int failureStreak: 0
    // Chromium reports ERR_NETWORK_CHANGED outside Qt's connection error domain.
    readonly property int networkChangedError: -21

    // The title moves to the login page after a logout, and back when the
    // phone links again; check once it has settled.
    onPageTitleChanged: if (!pane.loading) sessionCheck.restart()

    function reload() { if (pane.view) pane.view.reload() }
    function reloadWithoutCache() { if (pane.view) pane.view.reloadAndBypassCache() }
    // Open a WhatsApp link forwarded from the desktop.
    function openWhatsAppUrl(url) { if (pane.view) pane.view.url = url.toString() }

    // Put the cursor in the open chat's message box, waiting for the first
    // page load if the launch beat it.
    function focusComposer() {
        pane.composerPending = true
        if (pane.loadedOnce && !pane.loading)
            pane.applyComposerFocus()
    }
    function applyComposerFocus() {
        if (!pane.composerPending || !pane.view)
            return
        pane.composerPending = false
        pane.view.runJavaScript("(function () {"
            + " var box = document.querySelector('footer div[contenteditable=\"true\"]');"
            + " if (box) box.focus();"
            + " })()")
    }

    // Qt asks the app to pick a source for a call's screen share; the page's
    // request carries the lists, and the bridge turns a row into a selection.
    function chooseScreen(row) {
        sharePopup.chosen = true
        screenShare.selectScreen(row)
        sharePopup.close()
    }
    function chooseWindow(row) {
        sharePopup.chosen = true
        screenShare.selectWindow(row)
        sharePopup.close()
    }

    // Spellcheck follows the Omarchy language. English stays on as a fallback
    // so a language whose dictionary is not installed still underlines typos.
    function applySpellCheck(profile) {
        if (!profile)
            return
        const language = translator.language
        const languages = language.length > 0 ? [language] : []
        if (!languages.includes("en-US"))
            languages.push("en-US")
        profile.spellCheckLanguages = languages
        profile.spellCheckEnabled = true
    }
    function setZoomFactor(factor) {
        if (!pane.view)
            return
        // Round the step so repeated zooming never accumulates 1.2000000002.
        pane.view.zoomFactor = Math.round(Math.min(Math.max(factor, 0.5), 3.0) * 100) / 100
    }
    function zoomIn() { if (pane.view) pane.setZoomFactor(pane.view.zoomFactor + 0.1) }
    function zoomOut() { if (pane.view) pane.setZoomFactor(pane.view.zoomFactor - 0.1) }
    function resetZoom() { if (pane.view) pane.view.zoomFactor = 1.0 }

    // Login can finish before Wi-Fi or DNS is ready. Retry the failed
    // navigation in the same profile, even while the window is hidden.
    Timer {
        id: reconnectTimer
        interval: 2000
        onTriggered: {
            interval = Math.min(interval * 2, 30000)
            pane.reload()
        }
    }

    // The page settles its title a moment after loading: "WhatsApp Web" means
    // a phone has to link it, "WhatsApp" or "(3) WhatsApp" means it is linked.
    Timer {
        id: sessionCheck
        interval: 5000
        onTriggered: pane.checkSession()
    }

    function checkSession() {
        if (!pane.view || pane.loading)
            return
        const title = pane.pageTitle
        if (backend.titleIsLinked(title)) {
            pane.linkNotified = false
        } else if (!pane.linkNotified && backend.titleIsLogin(title)) {
            pane.linkNotified = true
            backend.notifyLinkNeeded()
        }
    }

    // Qt 6.9 and later create a profile from a prototype, and only once it is
    // complete: an early instance() is null, and a profile created with the old
    // WebEngineProfile type is incognito, which WhatsApp refuses to log into.
    WebEngineProfilePrototype {
        id: profilePrototype
        storageName: "oriel"
        persistentStoragePath: backend.profileFolder() + "/storage"
        cachePath: backend.profileFolder() + "/cache"
        // WhatsApp keeps the login in cookies and IndexedDB, so both must
        // survive a restart like they do in a browser.
        persistentCookiesPolicy: WebEngineProfile.ForcePersistentCookies
        httpCacheType: WebEngineProfile.DiskHttpCache
    }

    function showNotification(notification) {
        // A tag names the conversation; without one, every message gets its
        // own key so a click can still be routed back.
        const key = notification.tag.length > 0 ? notification.tag : "oriel-" + (++pane.notificationSeq)
        // Qt's WebEngineNotification has no icon property in QML, so this
        // app-only bridge turns it into a file the toast can draw.
        const icon = notificationIcons.save(notification)
        if (!backend.notifyMessage(notification.title, notification.message, key, icon)) {
            // Muted: tell the page this notification is closed without
            // disturbing an older toast still showing for the conversation.
            notification.show()
            notification.close()
            return
        }
        const previous = pane.liveNotifications[key]
        if (previous && previous !== notification)
            previous.close()
        pane.liveNotifications[key] = notification
        notification.closed.connect(function() {
            if (pane.liveNotifications[key] === notification)
                delete pane.liveNotifications[key]
        })
        notification.show()
    }

    function downloadRequested(download) {
        backend.prepareDownloadsFolder()
        download.downloadDirectory = backend.downloadsFolder()
        download.accept()
    }

    function downloadFinished(download) {
        if (download.state !== WebEngineDownloadRequest.DownloadCompleted)
            return
        const folder = download.downloadDirectory.replace(/\/+$/, "")
        backend.notifyDownload(qsTr("Download finished"), download.downloadFileName,
                               folder + "/" + download.downloadFileName)
    }

    // The view is made here, not written in place, so it is created after the
    // profile exists rather than with a profile that is still being set up.
    Loader {
        id: viewLoader
        anchors.fill: parent
    }

    Component {
        id: viewComponent

        WebEngineView {
            id: webView
            anchors.fill: parent
            profile: pane.profile
            backgroundColor: theme.background

            onLoadingChanged: function(info) {
                if (info.status === WebEngineView.LoadStartedStatus) {
                    reconnectTimer.stop()
                    sessionCheck.stop()
                    pane.failure = ""
                } else if (info.status === WebEngineView.LoadFailedStatus) {
                    pane.failure = info.errorString
                    if (info.errorDomain === WebEngineLoadingInfo.ConnectionErrorDomain
                            || info.errorDomain === WebEngineLoadingInfo.DnsErrorDomain
                            || info.errorCode === pane.networkChangedError) {
                        reconnectTimer.start()
                        // Several retries in a row is a real outage, not a
                        // Wi-Fi hop; say so once.
                        if (++pane.failureStreak >= 4 && !pane.offlineNotified) {
                            pane.offlineNotified = true
                            backend.notifyOffline()
                        }
                    }
                } else if (info.status === WebEngineView.LoadSucceededStatus) {
                    reconnectTimer.interval = 2000
                    pane.loadedOnce = true
                    pane.failureStreak = 0
                    pane.offlineNotified = false
                    sessionCheck.restart()
                    pane.applyComposerFocus()
                }
            }

            onRenderProcessTerminated: function(status, code) {
                pane.failure = qsTr("The WhatsApp page stopped unexpectedly.")
            }

            onZoomFactorChanged: backend.zoom = zoomFactor

            onPermissionRequested: function(request) {
                const internal = backend.isWhatsAppUrl(request.origin)
                const media = request.permissionType === WebEnginePermission.PermissionType.MediaAudioCapture
                           || request.permissionType === WebEnginePermission.PermissionType.MediaVideoCapture
                           || request.permissionType === WebEnginePermission.PermissionType.MediaAudioVideoCapture
                if (internal && (media || request.permissionType === WebEnginePermission.PermissionType.Notifications))
                    request.grant()
                else
                    request.deny()
            }

            onNewWindowRequested: function(request) {
                if (backend.isWhatsAppUrl(request.requestedUrl))
                    request.openIn(webView)
                else
                    backend.openExternal(request.requestedUrl.toString())
            }

            onFullScreenRequested: function(request) {
                request.accept()
                pane.fullScreenRequested(request.toggleOn)
            }

            onContextMenuRequested: function(request) {
                contextMenu.request = request
                contextMenu.popup()
            }

            onDesktopMediaRequested: function(request) {
                sharePopup.chosen = false
                sharePopup.settled = false
                screenShare.begin(request)
                sharePopup.open()
                shareWait.restart()
            }
        }
    }

    // A native menu instead of Chromium's own, with the actions WhatsApp Web
    // actually offers and the browser-level ones this window adds.
    Menu {
        id: contextMenu
        property var request: null
        onClosed: request = null

        // Right-clicking a misspelled word offers the page's corrections
        // before the usual actions, as Chromium's own menu would.
        Repeater {
            model: contextMenu.request ? contextMenu.request.spellCheckerSuggestions : []
            MenuItem {
                required property string modelData
                text: modelData
                onTriggered: pane.view.replaceMisspelledWord(modelData)
            }
        }
        MenuSeparator {
            visible: contextMenu.request
                     && contextMenu.request.spellCheckerSuggestions.length > 0
        }

        MenuItem {
            text: qsTr("Copy")
            enabled: contextMenu.request !== null && contextMenu.request.selectedText.length > 0
            onTriggered: pane.view.triggerWebAction(WebEngineView.Copy)
        }
        MenuItem {
            text: qsTr("Paste")
            enabled: contextMenu.request !== null && contextMenu.request.isContentEditable
            onTriggered: pane.view.triggerWebAction(WebEngineView.Paste)
        }
        MenuItem {
            text: qsTr("Select all")
            enabled: contextMenu.request !== null && contextMenu.request.isContentEditable
            onTriggered: pane.view.triggerWebAction(WebEngineView.SelectAll)
        }
        MenuSeparator {}
        MenuItem {
            text: qsTr("Copy link")
            visible: contextMenu.request !== null && contextMenu.request.linkUrl.toString().length > 0
            onTriggered: pane.view.triggerWebAction(WebEngineView.CopyLinkToClipboard)
        }
        MenuItem {
            text: qsTr("Open link in browser")
            visible: contextMenu.request !== null
                     && contextMenu.request.linkUrl.toString().length > 0
                     && !backend.isWhatsAppUrl(contextMenu.request.linkUrl)
            onTriggered: backend.openExternal(contextMenu.request.linkUrl.toString())
        }
        MenuSeparator {}
        MenuItem {
            text: qsTr("Reload")
            onTriggered: pane.reload()
        }
        MenuItem {
            text: qsTr("Reset zoom")
            onTriggered: pane.resetZoom()
        }
    }

    // The picker for a call's screen share. Qt hands over the sources; the
    // bridge answers with the chosen row, and closing without one cancels.
    Popup {
        id: sharePopup
        objectName: "share"
        anchors.centerIn: Overlay.overlay
        modal: true
        focus: true
        padding: 20
        width: 480
        property bool chosen: false
        // Set once the source lists have had a moment to fill; an empty pair
        // means this engine cannot enumerate anything to share.
        property bool settled: false

        background: Rectangle {
            color: theme.background
            border.color: theme.colors.selection
            radius: theme.radius
        }

        Timer {
            id: shareWait
            interval: 1500
            onTriggered: sharePopup.settled = true
        }

        ColumnLayout {
            spacing: 10

            Label {
                text: qsTr("Share your screen")
                font.pixelSize: 20
                font.bold: true
            }

            Label {
                Layout.preferredWidth: 440
                text: qsTr("Choose a screen or window to show in the call.")
                color: theme.colors.dark_foreground || theme.foreground
                wrapMode: Text.Wrap
            }

            Label {
                text: qsTr("Screens")
                visible: screenList.count > 0
                font.bold: true
                Layout.topMargin: 4
            }
            ListView {
                id: screenList
                visible: count > 0
                Layout.preferredWidth: 440
                Layout.preferredHeight: Math.min(count * 48, 160)
                clip: true
                model: screenShare.screens
                delegate: ItemDelegate {
                    width: ListView.view.width
                    text: model.display
                    onClicked: pane.chooseScreen(index)
                }
            }

            Label {
                text: qsTr("Windows")
                visible: windowList.count > 0
                font.bold: true
                Layout.topMargin: 4
            }
            ListView {
                id: windowList
                visible: count > 0
                Layout.preferredWidth: 440
                Layout.preferredHeight: Math.min(count * 48, 160)
                clip: true
                model: screenShare.windows
                delegate: ItemDelegate {
                    width: ListView.view.width
                    text: model.display.length > 0 ? model.display
                                                   : qsTr("Window %1").arg(index + 1)
                    onClicked: pane.chooseWindow(index)
                }
            }

            Label {
                Layout.preferredWidth: 440
                visible: sharePopup.settled && screenList.count === 0 && windowList.count === 0
                text: qsTr("This browser can't list screens or windows on this system, so Oriel can't start a share. You can share your screen from WhatsApp Web in your browser instead.")
                color: theme.colors.dark_foreground || theme.foreground
                wrapMode: Text.Wrap
            }

            Button {
                text: qsTr("Cancel")
                flat: true
                Layout.alignment: Qt.AlignRight
                Layout.topMargin: 6
                onClicked: sharePopup.close()
            }
        }

        // Dismissing the picker is the same as refusing to share.
        onClosed: if (!chosen) screenShare.cancel()
    }

    Connections {
        target: translator

        function onChanged() {
            pane.applySpellCheck(pane.profile)
        }
    }

    Connections {
        target: backend

        function onReloadRequested() {
            pane.reload()
        }

        function onNotificationClicked(tag) {
            const notification = pane.liveNotifications[tag]
            if (!notification)
                return
            delete pane.liveNotifications[tag]
            // The others were seen too, now that Oriel is coming forward.
            backend.clearNotifications()
            pane.activated()
            notification.click()
            notification.close()
        }

        function onNotificationActionInvoked(tag, action) {
            const notification = pane.liveNotifications[tag]
            if (!notification)
                return
            delete pane.liveNotifications[tag]
            if (action === "read") {
                // Telling the page the toast was clicked opens that
                // conversation, which is what marks it read, while the window
                // stays exactly where it is.
                notification.click()
                notification.close()
            } else if (action === "mute") {
                // An untagged notification gets a per-message route key, but
                // muting must last for the conversation, so use its title.
                backend.muteConversation(notification.tag.length > 0 ? tag : "title:" + notification.title)
                notification.close()
            } else {
                notification.close()
            }
        }

        function onNotificationClosed(tag) {
            const notification = pane.liveNotifications[tag]
            if (!notification)
                return
            delete pane.liveNotifications[tag]
            notification.close()
        }
    }

    // Started once the profile exists and its user agent is adjusted, so the
    // first request already looks like a browser WhatsApp knows.
    Component.onCompleted: {
        const p = profilePrototype.instance()
        if (!p) {
            pane.failure = qsTr("Oriel couldn't open its WhatsApp profile.")
            return
        }
        pane.profile = p
        pane.applySpellCheck(p)
        p.downloadPath = backend.downloadsFolder()
        // Grant desktop notifications up front. WhatsApp only asks for the
        // browser permission from its own settings, and a profile that never
        // saw that prompt keeps Notification.permission at "default", so
        // messages arrive without ever reaching the desktop. A dedicated
        // WhatsApp window wants them, so the answer is known in advance.
        const notifications = p.queryPermission("https://web.whatsapp.com",
                                                WebEnginePermission.PermissionType.Notifications)
        if (notifications.isValid && notifications.state !== WebEnginePermission.State.Granted)
            notifications.grant()
        // WhatsApp's browser check is happier with a plain Chrome. Chromium
        // itself still identifies honestly in the parts that matter.
        p.httpUserAgent = p.httpUserAgent.replace(/ QtWebEngine\/[0-9.]+/, "")
        p.presentNotification.connect(pane.showNotification)
        p.downloadRequested.connect(pane.downloadRequested)
        p.downloadFinished.connect(pane.downloadFinished)
        viewLoader.sourceComponent = viewComponent
        pane.view = viewLoader.item
        if (!pane.view) {
            pane.failure = qsTr("Oriel couldn't open its WhatsApp profile.")
            return
        }
        pane.view.zoomFactor = backend.zoom
        pane.view.url = "https://web.whatsapp.com/"
    }
}
