import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

ApplicationWindow {
    id: win
    width: 1040
    height: 720
    minimumWidth: 800
    minimumHeight: 520
    visible: true
    title: "Rows"
    color: theme.background

    Material.theme: theme.light ? Material.Light : Material.Dark
    Material.accent: theme.accent
    Material.background: theme.background
    Material.foreground: theme.foreground

    readonly property bool rightToLeft: Qt.application.layoutDirection === Qt.RightToLeft
    readonly property int body: theme.textSize
    // A query is typed, so bare keys stay with the field. Actions are Ctrl and a letter.
    readonly property int resultPage: {
        if (backend.resultId !== backend.selectedId)
            return 0
        if (backend.error !== "")
            return 1
        if (backend.columns.length > 0)
            return 2
        if (backend.resultText !== "" || backend.done)
            return 3
        return 0
    }

    function runQuery() {
        if (!backend.running)
            backend.run(queryField.text)
    }

    function colorOf(key, fallback) {
        const value = theme.colors[key]
        return value === undefined ? fallback : value
    }

    // Coming back to the window is the event that a database may have started.
    // There is no Docker event this process is allowed to hear.
    onActiveChanged: if (active)
        backend.refresh()

    Shortcut { sequence: "Ctrl+Return"; onActivated: runQuery() }
    Shortcut { sequence: "Ctrl+Enter"; onActivated: runQuery() }
    Shortcut { sequence: "Ctrl+."; onActivated: backend.cancel() }
    Shortcut { sequence: "Ctrl+R"; onActivated: backend.refresh() }
    Shortcut { sequence: "Ctrl+Up"; enabled: !help.opened; onActivated: backend.selected = Math.max(0, backend.selected - 1) }
    Shortcut { sequence: "Ctrl+Down"; enabled: !help.opened; onActivated: backend.selected = Math.min(backend.count() - 1, backend.selected + 1) }
    Shortcut { sequence: "F1"; onActivated: help.opened ? help.close() : help.open() }
    Shortcut { sequence: "Ctrl+?"; onActivated: help.opened ? help.close() : help.open() }
    Shortcut { sequence: "Ctrl+Q"; onActivated: Qt.quit() }
    Shortcut { sequence: "Ctrl+W"; onActivated: Qt.quit() }

    Item {
        anchors.fill: parent
        LayoutMirroring.enabled: win.rightToLeft
        LayoutMirroring.childrenInherit: true

        RowLayout {
            anchors.fill: parent
            spacing: 0

            Rectangle {
                Layout.preferredWidth: 280
                Layout.fillHeight: true
                color: win.colorOf("lighter_background", theme.background)

                ColumnLayout {
                    anchors.fill: parent
                    anchors.margins: 12
                    spacing: 8

                    Label {
                        Layout.fillWidth: true
                        text: qsTr("Databases")
                        font.pixelSize: win.body
                        font.bold: true
                        elide: Text.ElideRight
                        horizontalAlignment: Text.AlignLeft
                    }

                    ListView {
                        id: list
                        objectName: "list"
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        clip: true
                        spacing: 2
                        model: backend
                        currentIndex: backend.selected
                        delegate: Item {
                            required property int index
                            required property string engineId
                            required property string name
                            required property string shortStatus
                            required property string status
                            width: ListView.view.width
                            height: Math.max(52, win.body * 3)
                            objectName: "engine-" + engineId

                            Rectangle {
                                anchors.fill: parent
                                radius: Math.min(4, theme.radius)
                                color: ListView.isCurrentItem ? theme.accent : "transparent"
                                opacity: ListView.isCurrentItem ? 0.35 : 1
                            }
                            // The selection color can match the pane. A bar on the
                            // start edge stays visible on every theme.
                            Rectangle {
                                width: 4
                                height: parent.height
                                anchors.left: parent.left
                                color: theme.accent
                                visible: ListView.isCurrentItem
                            }
                            Column {
                                anchors.fill: parent
                                anchors.leftMargin: 16
                                anchors.rightMargin: 12
                                anchors.topMargin: 8
                                spacing: 2
                                LayoutMirroring.enabled: win.rightToLeft
                                LayoutMirroring.childrenInherit: true
                                Label {
                                    width: parent.width
                                    text: name
                                    font.pixelSize: win.body
                                    font.bold: ListView.isCurrentItem
                                    elide: Text.ElideRight
                                    horizontalAlignment: Text.AlignLeft
                                }
                                Label {
                                    width: parent.width
                                    text: shortStatus
                                    font.pixelSize: Math.max(11, win.body - 2)
                                    elide: Text.ElideRight
                                    horizontalAlignment: Text.AlignLeft
                                    color: status === "ready" ? win.colorOf("green", theme.foreground)
                                           : status === "checking" ? win.colorOf("muted", theme.foreground)
                                           : win.colorOf("red", theme.foreground)
                                }
                            }
                            MouseArea {
                                anchors.fill: parent
                                onClicked: backend.selected = index
                            }
                        }
                    }
                }
            }

            Rectangle {
                Layout.preferredWidth: 1
                Layout.fillHeight: true
                color: win.colorOf("selection", theme.foreground)
            }

            ColumnLayout {
                Layout.fillWidth: true
                Layout.fillHeight: true
                spacing: 10

                ColumnLayout {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    Layout.leftMargin: 20
                    Layout.rightMargin: 20
                    Layout.topMargin: 16
                    Layout.bottomMargin: 16
                    spacing: 10

                    Label {
                        objectName: "title"
                        Layout.fillWidth: true
                        text: backend.selectedName
                        font.pixelSize: win.body + 8
                        font.bold: true
                        elide: Text.ElideRight
                        horizontalAlignment: Text.AlignLeft
                    }
                    Label {
                        objectName: "detail"
                        Layout.fillWidth: true
                        text: backend.selectedDetail
                        wrapMode: Text.Wrap
                        font.pixelSize: win.body
                        horizontalAlignment: Text.AlignLeft
                        color: win.colorOf("muted", theme.foreground)
                    }

                    Label {
                        text: qsTr("Query")
                        font.pixelSize: win.body
                        font.bold: true
                        horizontalAlignment: Text.AlignLeft
                    }

                    Item {
                        Layout.fillWidth: true
                        Layout.preferredHeight: Math.max(120, win.body * 7)

                        TextArea {
                            id: queryField
                            objectName: "query"
                            anchors.fill: parent
                            wrapMode: TextEdit.Wrap
                            selectByMouse: true
                            // A replaced background drops the control's own padding,
                            // and Material floats placeholderText over the border.
                            topPadding: 8
                            bottomPadding: 8
                            leftPadding: 10
                            rightPadding: 10
                            // SQL stays left to right in every language.
                            LayoutMirroring.enabled: false
                            horizontalAlignment: Text.AlignLeft
                            font.family: "monospace"
                            font.pixelSize: win.body
                            color: theme.foreground
                            Material.roundedScale: theme.radius
                            background: Rectangle {
                                color: theme.light ? theme.background : win.colorOf("lighter_background", theme.background)
                                radius: Math.min(4, theme.radius)
                                border.color: queryField.activeFocus ? theme.accent : win.colorOf("selection", theme.foreground)
                                border.width: 1
                            }
                        }
                        Label {
                            anchors.left: parent.left
                            anchors.top: parent.top
                            anchors.leftMargin: 10
                            anchors.topMargin: 8
                            visible: queryField.length === 0
                            enabled: false
                            text: backend.selectedExample
                            color: win.colorOf("muted", theme.foreground)
                            font: queryField.font
                        }
                    }

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 8

                        Button {
                            id: runButton
                            objectName: "runButton"
                            text: qsTr("Run")
                            highlighted: true
                            enabled: backend.selectedReady && !backend.running && queryField.length > 0
                            font.pixelSize: win.body
                            Material.roundedScale: theme.radius
                            focusPolicy: Qt.NoFocus
                            onClicked: win.runQuery()
                            contentItem: Label {
                                text: runButton.text
                                font: runButton.font
                                color: runButton.enabled ? theme.accentForeground : win.colorOf("muted", theme.foreground)
                                horizontalAlignment: Text.AlignHCenter
                                verticalAlignment: Text.AlignVCenter
                            }
                        }
                        Button {
                            objectName: "cancelButton"
                            text: qsTr("Cancel")
                            visible: backend.running
                            font.pixelSize: win.body
                            Material.roundedScale: theme.radius
                            focusPolicy: Qt.NoFocus
                            onClicked: backend.cancel()
                        }
                        Label {
                            visible: backend.running
                            text: qsTr("Running...")
                            font.pixelSize: win.body
                            color: win.colorOf("muted", theme.foreground)
                        }
                        Item { Layout.fillWidth: true }
                        Label {
                            visible: win.resultPage === 2
                            text: qsTr("%Ln rows", "", backend.rows.length)
                            font.pixelSize: win.body
                            color: win.colorOf("muted", theme.foreground)
                        }
                    }

                    Label {
                        objectName: "notice"
                        Layout.fillWidth: true
                        visible: backend.resultId === backend.selectedId && backend.truncated
                        text: qsTr("Showing the first part of a long result.")
                        wrapMode: Text.Wrap
                        font.pixelSize: win.body
                        color: win.colorOf("yellow", theme.foreground)
                    }

                    StackLayout {
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        currentIndex: win.resultPage

                        Item {
                            Label {
                                objectName: "empty"
                                anchors.left: parent.left
                                anchors.right: parent.right
                                anchors.top: parent.top
                                text: qsTr("Run a query to see rows here.")
                                wrapMode: Text.Wrap
                                font.pixelSize: win.body
                                color: win.colorOf("muted", theme.foreground)
                            }
                        }
                        Item {
                            Label {
                                objectName: "error"
                                anchors.left: parent.left
                                anchors.right: parent.right
                                anchors.top: parent.top
                                text: backend.error
                                wrapMode: Text.Wrap
                                font.pixelSize: win.body
                                color: win.colorOf("red", theme.foreground)
                            }
                        }
                        Item {
                            // Columns stay left to right; the pane around them mirrors.
                            LayoutMirroring.enabled: false

                            Rectangle {
                                id: resultHeader
                                anchors.left: parent.left
                                anchors.right: parent.right
                                anchors.top: parent.top
                                height: win.body + 16
                                color: win.colorOf("selection", "transparent")
                                Row {
                                    anchors.fill: parent
                                    anchors.leftMargin: 8
                                    spacing: 0
                                    Repeater {
                                        model: backend.columns
                                        Label {
                                            required property string modelData
                                            width: 160
                                            height: resultHeader.height
                                            text: modelData
                                            font.bold: true
                                            font.family: "monospace"
                                            font.pixelSize: win.body
                                            elide: Text.ElideRight
                                            verticalAlignment: Text.AlignVCenter
                                        }
                                    }
                                }
                            }
                            ListView {
                                objectName: "result"
                                anchors.left: parent.left
                                anchors.right: parent.right
                                anchors.top: resultHeader.bottom
                                anchors.bottom: parent.bottom
                                clip: true
                                spacing: 0
                                model: backend.rows
                                delegate: Rectangle {
                                    required property var modelData
                                    required property int index
                                    width: ListView.view.width
                                    height: Math.max(28, win.body + 14)
                                    color: index % 2 === 0 ? "transparent" : win.colorOf("lighter_background", "transparent")
                                    Row {
                                        anchors.fill: parent
                                        anchors.leftMargin: 8
                                        Repeater {
                                            model: modelData
                                            Label {
                                                required property int index
                                                required property var modelData
                                                objectName: index === 0 ? "cell" : ""
                                                width: 160
                                                height: parent.height
                                                text: modelData
                                                font.family: "monospace"
                                                font.pixelSize: win.body
                                                elide: Text.ElideRight
                                                verticalAlignment: Text.AlignVCenter
                                            }
                                        }
                                    }
                                }
                            }
                            Label {
                                anchors.left: parent.left
                                anchors.top: resultHeader.bottom
                                anchors.topMargin: 8
                                anchors.leftMargin: 8
                                visible: backend.rows.length === 0
                                text: qsTr("No rows.")
                                font.pixelSize: win.body
                                color: win.colorOf("muted", theme.foreground)
                            }
                        }
                        Item {
                            TextArea {
                                objectName: "resultText"
                                anchors.fill: parent
                                text: backend.resultText !== "" ? backend.resultText : qsTr("Done.")
                                readOnly: true
                                wrapMode: TextEdit.Wrap
                                selectByMouse: true
                                LayoutMirroring.enabled: false
                                horizontalAlignment: Text.AlignLeft
                                font.family: "monospace"
                                font.pixelSize: win.body
                                color: theme.foreground
                                background: null
                            }
                        }
                    }
                }
            }
        }
    }

    Popup {
        id: help
        objectName: "help"
        anchors.centerIn: Overlay.overlay
        modal: true
        focus: true
        padding: 24
        Material.roundedScale: theme.radius
        background: Rectangle {
            color: theme.background
            border.color: win.colorOf("selection", theme.foreground)
            radius: theme.radius
        }

        ColumnLayout {
            implicitWidth: 520
            spacing: 8
            LayoutMirroring.enabled: win.rightToLeft
            LayoutMirroring.childrenInherit: true

            Label {
                text: qsTr("Shortcuts")
                font.pixelSize: win.body + 4
                font.bold: true
                Layout.bottomMargin: 8
            }
            Repeater {
                model: [
                    { keys: "Ctrl+Enter", action: qsTr("Run the query") },
                    { keys: "Ctrl+.", action: qsTr("Cancel the query") },
                    { keys: "Ctrl+R", action: qsTr("Refresh status") },
                    { keys: "Ctrl+Up / Ctrl+Down", action: qsTr("Previous or next database") },
                    { keys: "F1  Ctrl+?", action: qsTr("Show or hide the shortcuts") },
                    { keys: "Ctrl+Q", action: qsTr("Quit") },
                    { keys: "Ctrl+W", action: qsTr("Close") }
                ]
                delegate: RowLayout {
                    required property var modelData
                    spacing: 16
                    Layout.fillWidth: true

                    Label {
                        Layout.preferredWidth: 180
                        text: modelData.keys
                        color: theme.accent
                        font.bold: true
                        font.pixelSize: win.body
                    }
                    Label {
                        Layout.fillWidth: true
                        text: modelData.action
                        wrapMode: Text.Wrap
                        font.pixelSize: win.body
                    }
                }
            }
        }
    }

    Component.onCompleted: {
        queryField.forceActiveFocus()
        if (backend.draft !== "") {
            queryField.text = backend.draft
            queryField.cursorPosition = queryField.length
        }
    }
}
