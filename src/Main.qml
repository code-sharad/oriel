import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

ApplicationWindow {
    id: win
    width: 1180
    height: 780
    minimumWidth: 720
    minimumHeight: 520
    property bool startHidden: false
    visible: !startHidden
    // WhatsApp puts its unread count in the page title, so the window and the
    // dock follow it. Before the page has a title, the app's own name.
    title: win.page && win.page.pageTitle.length > 0 ? win.page.pageTitle : "Relay"
    color: theme.background

    Material.theme: theme.light ? Material.Light : Material.Dark
    Material.accent: theme.accent
    Material.background: theme.background
    Material.foreground: theme.foreground

    readonly property bool rightToLeft: Qt.application.layoutDirection === Qt.RightToLeft
    readonly property var page: webLoader.item

    // A whatsapp:// link from the desktop asks the page to open that chat.
    function openWhatsAppUrl(url) {
        if (webLoader.item)
            webLoader.item.openWhatsAppUrl(url)
    }

    // `relay --compose` puts the cursor in the open chat's message box.
    function focusComposer() {
        if (webLoader.item)
            webLoader.item.focusComposer()
    }

    // The window is the page, and the process is what keeps notifications
    // coming: closing hides it, and Ctrl+Q quits. The next launch finds this
    // process through its local socket and brings the window straight back.
    onClosing: function(close) {
        close.accepted = false
        win.hide()
    }

    // WhatsApp is a page you type into, so the bare keys belong to it. Every
    // shortcut here is on Ctrl (or F1), and nothing is claimed by a single
    // letter.
    Shortcut { sequence: "F1"; onActivated: help.opened ? help.close() : help.open() }
    Shortcut { sequence: "Ctrl+?"; onActivated: help.opened ? help.close() : help.open() }
    Shortcut { sequence: "Ctrl+R"; onActivated: if (win.page) win.page.reload() }
    Shortcut { sequence: "Ctrl+Shift+R"; onActivated: if (win.page) win.page.reloadWithoutCache() }
    Shortcut { sequences: ["Ctrl++", "Ctrl+="]; onActivated: if (win.page) win.page.zoomIn() }
    Shortcut { sequence: "Ctrl+-"; onActivated: if (win.page) win.page.zoomOut() }
    Shortcut { sequence: "Ctrl+0"; onActivated: if (win.page) win.page.resetZoom() }
    Shortcut { sequence: "Ctrl+W"; onActivated: win.close() }
    Shortcut { sequence: "Ctrl+Q"; onActivated: Qt.quit() }

    // Right-to-left languages mirror the chrome; the web page follows its own
    // language, which WhatsApp stores per account.
    Item {
        anchors.fill: parent
        LayoutMirroring.enabled: win.rightToLeft
        LayoutMirroring.childrenInherit: true

        Loader {
            id: webLoader
            anchors.fill: parent
            active: backend.webEnabled
            source: "WebPane.qml"
        }

        // The page asks the window for the full screen (a photo or a video)
        // and for the front (a notification was clicked). The loader's item is
        // a plain QObject to the lint, so the signals are named here instead.
        Connections {
            target: webLoader.item

            function onFullScreenRequested(on) {
                win.visibility = on ? Window.FullScreen : Window.Windowed
            }
            function onActivated() {
                win.show()
                win.requestActivate()
                win.raise()
            }
        }

        // The first load only: a reload behind you keeps the page visible.
        Rectangle {
            id: loadingOverlay
            anchors.fill: parent
            z: 5
            visible: backend.webEnabled && (win.page ? (win.page.loading && !win.page.loadedOnce) : true)
            color: theme.background

            ColumnLayout {
                anchors.centerIn: parent
                spacing: 18

                BusyIndicator {
                    Layout.alignment: Qt.AlignHCenter
                    running: loadingOverlay.visible
                    Material.accent: theme.accent
                }

                Label {
                    text: qsTr("Connecting to WhatsApp…")
                    color: theme.colors.dark_foreground || theme.foreground
                }
            }
        }

        // A page that can't load says so, and offers to try again, rather than
        // leaving an empty window.
        Rectangle {
            anchors.fill: parent
            z: 6
            visible: backend.webEnabled && win.page !== null && win.page.failed
            color: theme.background

            ColumnLayout {
                anchors.centerIn: parent
                width: Math.min(parent.width - 64, 420)
                spacing: 16

                Label {
                    Layout.fillWidth: true
                    text: qsTr("Couldn't open WhatsApp")
                    font.pixelSize: 24
                    horizontalAlignment: Text.AlignHCenter
                    wrapMode: Text.Wrap
                }

                Label {
                    Layout.fillWidth: true
                    text: qsTr("The page didn't load. Check your internet connection and try again.")
                    color: theme.colors.dark_foreground || theme.foreground
                    horizontalAlignment: Text.AlignHCenter
                    wrapMode: Text.Wrap
                }

                Label {
                    objectName: "failureDetail"
                    Layout.fillWidth: true
                    visible: text.length > 0
                    text: win.page ? win.page.failure : ""
                    color: theme.colors.muted || theme.colors.dark_foreground || theme.foreground
                    font.pixelSize: 12
                    horizontalAlignment: Text.AlignHCenter
                    wrapMode: Text.Wrap
                }

                Button {
                    id: retryButton
                    objectName: "retry"
                    Layout.alignment: Qt.AlignHCenter
                    text: qsTr("Try again")
                    highlighted: true
                    Material.roundedScale: theme.radius
                    onClicked: if (win.page) win.page.reload()
                    contentItem: Label {
                        text: retryButton.text
                        font: retryButton.font
                        color: theme.accentForeground
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                    }
                }
            }
        }

        // How to link the phone on the first run. It stays until it's read, so
        // a session that already exists never shows it again.
        Rectangle {
            id: hint
            objectName: "hint"
            z: 50
            visible: !backend.hintDismissed
            anchors.horizontalCenter: parent.horizontalCenter
            anchors.bottom: parent.bottom
            anchors.bottomMargin: 16
            width: Math.min(parent.width - 32, 620)
            height: hintRow.implicitHeight + 28
            radius: theme.radius
            color: theme.colors.selection || theme.background
            border.width: 1
            border.color: theme.colors.muted || theme.foreground

            RowLayout {
                id: hintRow
                anchors.fill: parent
                anchors.margins: 14
                spacing: 14
                LayoutMirroring.enabled: win.rightToLeft
                LayoutMirroring.childrenInherit: true

                Label {
                    Layout.fillWidth: true
                    text: qsTr("On your phone, open WhatsApp, go to Linked devices, and scan the code here.")
                    wrapMode: Text.Wrap
                    verticalAlignment: Text.AlignVCenter
                }

                Button {
                    id: hintDismiss
                    objectName: "hintDismiss"
                    text: qsTr("Got it")
                    flat: true
                    Material.roundedScale: theme.radius
                    onClicked: backend.dismissHint()
                }
            }
        }

        // A scrollable-looking empty area is never left behind: the loader is
        // the page, and the hint and overlays sit above it.
    }

    Popup {
        id: help
        objectName: "help"
        anchors.centerIn: Overlay.overlay
        modal: true
        focus: true
        padding: 24
        background: Rectangle {
            color: theme.background
            border.color: theme.colors.selection
            radius: theme.radius
        }

        ColumnLayout {
            spacing: 10
            LayoutMirroring.enabled: win.rightToLeft
            LayoutMirroring.childrenInherit: true

            Label {
                text: qsTr("Shortcuts")
                font.pixelSize: 22
                font.bold: true
            }

            Repeater {
                model: [
                    { keys: "F1  Ctrl+?", action: qsTr("Show or hide the shortcuts") },
                    { keys: "Ctrl+R", action: qsTr("Reload") },
                    { keys: "Ctrl+Shift+R", action: qsTr("Reload without cache") },
                    { keys: "Ctrl++", action: qsTr("Zoom in") },
                    { keys: "Ctrl+-", action: qsTr("Zoom out") },
                    { keys: "Ctrl+0", action: qsTr("Reset zoom") },
                    { keys: "Ctrl+W", action: qsTr("Hide window") },
                    { keys: "Ctrl+Q", action: qsTr("Quit") }
                ]
                delegate: RowLayout {
                    required property var modelData
                    spacing: 24

                    Label {
                        Layout.preferredWidth: 120
                        text: modelData.keys
                        color: theme.accent
                        font.bold: true
                    }
                    Label { text: modelData.action }
                }
            }

            Label {
                Layout.topMargin: 12
                Layout.preferredWidth: 440
                text: qsTr("Closing the window keeps Relay running, so messages can still reach you. Use Ctrl+Q to quit.")
                color: theme.colors.dark_foreground || theme.foreground
                wrapMode: Text.Wrap
                font.pixelSize: 13
            }

            Label {
                Layout.preferredWidth: 440
                text: qsTr("Relay only shows WhatsApp Web; your messages stay end-to-end encrypted by WhatsApp.")
                color: theme.colors.dark_foreground || theme.foreground
                wrapMode: Text.Wrap
                font.pixelSize: 13
            }
        }
    }
}
