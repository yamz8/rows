import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

ApplicationWindow {
    id: win
    width: 1100
    height: 760
    minimumWidth: 860
    minimumHeight: 560
    visible: true
    title: "Rows"
    color: theme.background

    Material.theme: theme.light ? Material.Light : Material.Dark
    Material.accent: theme.accent
    Material.background: theme.background
    Material.foreground: theme.foreground

    readonly property bool rightToLeft: Qt.application.layoutDirection === Qt.RightToLeft
    readonly property int body: theme.textSize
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
    readonly property color statusInk: {
        const status = backend.selectedStatus
        if (status === "ready")
            return colorOf("green", theme.foreground)
        if (status === "checking")
            return colorOf("muted", theme.foreground)
        return colorOf("red", theme.foreground)
    }

    function runQuery() {
        if (!backend.running)
            backend.run(queryField.text)
    }

    function colorOf(key, fallback) {
        const value = theme.colors[key]
        return value === undefined ? fallback : value
    }

    function kindTitle() {
        if (backend.selectedKind === "keys")
            return qsTr("Keys")
        if (backend.selectedKind === "collections")
            return qsTr("Collections")
        return qsTr("Tables")
    }

    function kindEmpty() {
        if (backend.selectedKind === "keys")
            return qsTr("No keys yet.")
        if (backend.selectedKind === "collections")
            return qsTr("No collections yet.")
        return qsTr("No tables yet.")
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

    component Mark: Rectangle {
        property string letter
        property bool on: false
        width: 32
        height: 32
        radius: 16
        color: on ? theme.accent : win.colorOf("selection", theme.background)
        Label {
            anchors.centerIn: parent
            text: letter
            font.bold: true
            font.pixelSize: Math.max(11, win.body - 1)
            color: on ? theme.accentForeground : theme.foreground
        }
    }

    component Chip: Rectangle {
        property string label
        property color ink: win.colorOf("muted", theme.foreground)
        radius: Math.min(4, theme.radius)
        color: win.colorOf("selection", theme.background)
        implicitWidth: chipLabel.implicitWidth + 16
        implicitHeight: win.body + 8
        Label {
            id: chipLabel
            anchors.centerIn: parent
            text: label
            font.pixelSize: Math.max(11, win.body - 1)
            color: ink
        }
    }

    Item {
        anchors.fill: parent
        LayoutMirroring.enabled: win.rightToLeft
        LayoutMirroring.childrenInherit: true

        RowLayout {
            anchors.fill: parent
            spacing: 0

            Rectangle {
                Layout.preferredWidth: 276
                Layout.fillHeight: true
                color: win.colorOf("lighter_background", theme.background)

                ColumnLayout {
                    anchors.fill: parent
                    anchors.margins: 12
                    spacing: 8

                    RowLayout {
                        Layout.fillWidth: true
                        Label {
                            text: qsTr("Databases")
                            font.pixelSize: Math.max(11, win.body - 1)
                            font.bold: true
                            font.letterSpacing: 0.6
                            color: win.colorOf("muted", theme.foreground)
                            elide: Text.ElideRight
                            Layout.fillWidth: true
                            horizontalAlignment: Text.AlignLeft
                        }
                        Chip { label: backend.count() }
                    }

                    ListView {
                        id: list
                        objectName: "list"
                        Layout.fillWidth: true
                        Layout.preferredHeight: Math.min(backend.count() * 62, 392)
                        Layout.maximumHeight: 392
                        clip: true
                        spacing: 4
                        model: backend
                        currentIndex: backend.selected
                        boundsBehavior: Flickable.StopAtBounds
                        delegate: Item {
                            required property int index
                            required property string engineId
                            required property string name
                            required property string shortStatus
                            required property string status
                            required property int port
                            width: ListView.view.width
                            height: 58
                            objectName: "engine-" + engineId

                            Rectangle {
                                anchors.fill: parent
                                radius: Math.min(4, theme.radius)
                                color: ListView.isCurrentItem ? theme.accent
                                     : cardMouse.containsMouse ? win.colorOf("selection", "transparent")
                                     : "transparent"
                                opacity: ListView.isCurrentItem ? 0.2 : 1
                            }
                            Rectangle {
                                width: 3
                                height: parent.height - 12
                                anchors.left: parent.left
                                anchors.verticalCenter: parent.verticalCenter
                                radius: 1
                                color: theme.accent
                                visible: ListView.isCurrentItem
                            }
                            Row {
                                anchors.fill: parent
                                anchors.leftMargin: 12
                                anchors.rightMargin: 10
                                anchors.topMargin: 10
                                spacing: 10
                                LayoutMirroring.enabled: win.rightToLeft
                                LayoutMirroring.childrenInherit: true
                                Mark {
                                    letter: engineId === "postgres" ? "Pg" : engineId === "mysql" ? "My"
                                         : engineId === "mariadb" ? "Ma" : engineId === "redis" ? "Rd"
                                         : engineId === "mongodb" ? "Mo" : engineId === "mssql" ? "Ms"
                                         : name.charAt(0)
                                    on: ListView.isCurrentItem
                                    anchors.verticalCenter: parent.verticalCenter
                                }
                                Column {
                                    width: parent.width - 38
                                    anchors.verticalCenter: parent.verticalCenter
                                    spacing: 2
                                    Label {
                                        width: parent.width
                                        text: name
                                        font.pixelSize: win.body
                                        font.bold: ListView.isCurrentItem
                                        elide: Text.ElideRight
                                        horizontalAlignment: Text.AlignLeft
                                    }
                                    Row {
                                        spacing: 6
                                        LayoutMirroring.enabled: win.rightToLeft
                                        Rectangle {
                                            width: 8
                                            height: 8
                                            radius: 4
                                            anchors.verticalCenter: parent.verticalCenter
                                            color: status === "ready" ? win.colorOf("green", theme.foreground)
                                                 : status === "checking" ? win.colorOf("muted", theme.foreground)
                                                 : win.colorOf("red", theme.foreground)
                                        }
                                        Label {
                                            text: shortStatus
                                            font.pixelSize: Math.max(11, win.body - 2)
                                            color: win.colorOf("muted", theme.foreground)
                                            horizontalAlignment: Text.AlignLeft
                                        }
                                        Label {
                                            text: port
                                            font.pixelSize: Math.max(11, win.body - 2)
                                            font.family: "monospace"
                                            color: win.colorOf("muted", theme.foreground)
                                        }
                                    }
                                }
                            }
                            MouseArea {
                                id: cardMouse
                                anchors.fill: parent
                                hoverEnabled: true
                                onClicked: backend.selected = index
                            }
                        }
                    }

                    Rectangle {
                        Layout.fillWidth: true
                        Layout.preferredHeight: 1
                        color: win.colorOf("selection", theme.foreground)
                        visible: backend.selectedReady
                    }

                    Label {
                        visible: backend.selectedReady
                        text: win.kindTitle()
                        font.pixelSize: Math.max(11, win.body - 1)
                        font.bold: true
                        font.letterSpacing: 0.6
                        color: win.colorOf("muted", theme.foreground)
                        horizontalAlignment: Text.AlignLeft
                    }

                    ListView {
                        id: tables
                        objectName: "tables"
                        visible: backend.selectedReady
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        clip: true
                        spacing: 2
                        model: backend.tables
                        boundsBehavior: Flickable.StopAtBounds
                        delegate: Rectangle {
                            required property string modelData
                            required property int index
                            width: ListView.view.width
                            height: Math.max(28, win.body + 12)
                            radius: Math.min(4, theme.radius)
                            color: tableMouse.containsMouse ? win.colorOf("selection", "transparent") : "transparent"
                            Label {
                                anchors.fill: parent
                                anchors.leftMargin: 10
                                anchors.rightMargin: 10
                                text: modelData
                                font.family: "monospace"
                                font.pixelSize: win.body
                                elide: Text.ElideRight
                                verticalAlignment: Text.AlignVCenter
                                horizontalAlignment: Text.AlignLeft
                            }
                            MouseArea {
                                id: tableMouse
                                anchors.fill: parent
                                hoverEnabled: true
                                onClicked: {
                                    queryField.text = backend.previewQuery(modelData)
                                    queryField.cursorPosition = queryField.length
                                    win.runQuery()
                                }
                            }
                        }
                    }

                    Label {
                        visible: backend.selectedReady && backend.tablesLoaded && backend.tables.length === 0
                        text: win.kindEmpty()
                        wrapMode: Text.Wrap
                        Layout.fillWidth: true
                        font.pixelSize: win.body
                        color: win.colorOf("muted", theme.foreground)
                        horizontalAlignment: Text.AlignLeft
                    }
                    Label {
                        visible: backend.selectedReady && !backend.tablesLoaded
                        text: qsTr("Checking...")
                        font.pixelSize: win.body
                        color: win.colorOf("muted", theme.foreground)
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
                spacing: 0

                ColumnLayout {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    Layout.leftMargin: 18
                    Layout.rightMargin: 18
                    Layout.topMargin: 14
                    Layout.bottomMargin: 10
                    spacing: 12

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 10
                        Label {
                            objectName: "title"
                            text: backend.selectedName
                            font.pixelSize: win.body + 10
                            font.bold: true
                            elide: Text.ElideRight
                            Layout.fillWidth: true
                            horizontalAlignment: Text.AlignLeft
                        }
                        Chip {
                            label: backend.selectedShort
                            ink: win.statusInk
                        }
                    }

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 8
                        Chip { label: "127.0.0.1:" + backend.selectedPort }
                        Chip {
                            label: backend.selectedUser
                            visible: backend.selectedUser !== ""
                        }
                        Item { Layout.fillWidth: true }
                    }

                    Label {
                        objectName: "detail"
                        Layout.fillWidth: true
                        visible: !backend.selectedReady
                        text: backend.selectedDetail
                        wrapMode: Text.Wrap
                        font.pixelSize: win.body
                        horizontalAlignment: Text.AlignLeft
                        color: win.colorOf("muted", theme.foreground)
                    }

                    Rectangle {
                        Layout.fillWidth: true
                        Layout.preferredHeight: Math.max(132, win.body * 8)
                        radius: theme.radius
                        color: theme.light ? theme.background : win.colorOf("lighter_background", theme.background)
                        border.color: queryField.activeFocus ? theme.accent : win.colorOf("selection", theme.foreground)
                        border.width: 1
                        clip: true

                        ColumnLayout {
                            anchors.fill: parent
                            anchors.margins: 8
                            spacing: 6

                            RowLayout {
                                Layout.fillWidth: true
                                spacing: 8
                                Label {
                                    text: qsTr("Query")
                                    font.pixelSize: win.body
                                    font.bold: true
                                    horizontalAlignment: Text.AlignLeft
                                }
                                Chip { label: "Ctrl+Enter" }
                                Item { Layout.fillWidth: true }
                                Label {
                                    visible: backend.running
                                    text: qsTr("Running...")
                                    font.pixelSize: win.body
                                    color: win.colorOf("muted", theme.foreground)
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
                            }

                            Item {
                                Layout.fillWidth: true
                                Layout.fillHeight: true
                                TextArea {
                                    id: queryField
                                    objectName: "query"
                                    anchors.fill: parent
                                    wrapMode: TextEdit.Wrap
                                    selectByMouse: true
                                    topPadding: 4
                                    bottomPadding: 4
                                    leftPadding: 2
                                    rightPadding: 2
                                    LayoutMirroring.enabled: false
                                    horizontalAlignment: Text.AlignLeft
                                    font.family: "monospace"
                                    font.pixelSize: win.body
                                    color: theme.foreground
                                    background: null
                                }
                                Label {
                                    anchors.left: parent.left
                                    anchors.top: parent.top
                                    anchors.leftMargin: 2
                                    anchors.topMargin: 4
                                    visible: queryField.length === 0
                                    enabled: false
                                    text: backend.selectedExample
                                    color: win.colorOf("muted", theme.foreground)
                                    font: queryField.font
                                }
                            }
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

                    Rectangle {
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        radius: theme.radius
                        color: theme.background
                        border.color: win.colorOf("selection", theme.foreground)
                        border.width: 1
                        clip: true

                        Item {
                            anchors.fill: parent
                            visible: win.resultPage === 2

                            Rectangle {
                                id: resultHeader
                                anchors.left: parent.left
                                anchors.right: parent.right
                                anchors.top: parent.top
                                height: win.body + 18
                                color: win.colorOf("selection", "transparent")
                                RowLayout {
                                    anchors.fill: parent
                                    anchors.leftMargin: 12
                                    anchors.rightMargin: 12
                                    Label {
                                        text: qsTr("Result")
                                        font.bold: true
                                        font.pixelSize: win.body
                                        Layout.fillWidth: true
                                    }
                                    Label {
                                        text: qsTr("%Ln rows", "", backend.rows.length)
                                        font.pixelSize: Math.max(11, win.body - 1)
                                        color: win.colorOf("muted", theme.foreground)
                                    }
                                }
                            }
                            Row {
                                id: columnNames
                                anchors.left: parent.left
                                anchors.right: parent.right
                                anchors.top: resultHeader.bottom
                                height: win.body + 12
                                spacing: 0
                                Repeater {
                                    model: backend.columns
                                    Label {
                                        required property string modelData
                                        width: 168
                                        height: columnNames.height
                                        leftPadding: 10
                                        text: modelData
                                        font.bold: true
                                        font.family: "monospace"
                                        font.pixelSize: Math.max(11, win.body - 1)
                                        color: win.colorOf("muted", theme.foreground)
                                        elide: Text.ElideRight
                                        verticalAlignment: Text.AlignVCenter
                                    }
                                }
                            }
                            ListView {
                                objectName: "result"
                                anchors.left: parent.left
                                anchors.right: parent.right
                                anchors.top: columnNames.bottom
                                anchors.bottom: parent.bottom
                                clip: true
                                model: backend.rows
                                delegate: Rectangle {
                                    required property var modelData
                                    required property int index
                                    width: ListView.view.width
                                    height: Math.max(30, win.body + 14)
                                    color: rowMouse.containsMouse ? win.colorOf("selection", "transparent")
                                         : index % 2 === 0 ? "transparent"
                                         : win.colorOf("lighter_background", "transparent")
                                    Row {
                                        anchors.fill: parent
                                        spacing: 0
                                        Repeater {
                                            model: modelData
                                            Label {
                                                required property int index
                                                required property var modelData
                                                objectName: index === 0 ? "cell" : ""
                                                width: 168
                                                height: parent.height
                                                leftPadding: 10
                                                text: modelData
                                                font.family: "monospace"
                                                font.pixelSize: win.body
                                                elide: Text.ElideRight
                                                verticalAlignment: Text.AlignVCenter
                                            }
                                        }
                                    }
                                    MouseArea {
                                        id: rowMouse
                                        anchors.fill: parent
                                        hoverEnabled: true
                                    }
                                }
                            }
                        }

                        TextArea {
                            anchors.fill: parent
                            anchors.margins: 12
                            visible: win.resultPage === 3
                            objectName: "resultText"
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

                        Column {
                            anchors.centerIn: parent
                            width: Math.min(parent.width - 48, 420)
                            spacing: 8
                            visible: win.resultPage === 0 || win.resultPage === 1
                            Label {
                                width: parent.width
                                horizontalAlignment: Text.AlignHCenter
                                text: win.resultPage === 1 ? backend.error : qsTr("No result yet")
                                wrapMode: Text.Wrap
                                font.pixelSize: win.body + 2
                                font.bold: win.resultPage !== 1
                                color: win.resultPage === 1 ? win.colorOf("red", theme.foreground) : theme.foreground
                            }
                            Label {
                                width: parent.width
                                horizontalAlignment: Text.AlignHCenter
                                visible: win.resultPage === 0
                                text: backend.selectedReady ? qsTr("Run a query, or pick a table.") : backend.selectedDetail
                                wrapMode: Text.Wrap
                                font.pixelSize: win.body
                                color: win.colorOf("muted", theme.foreground)
                            }
                        }
                    }
                }

                Rectangle {
                    Layout.fillWidth: true
                    Layout.preferredHeight: 1
                    color: win.colorOf("selection", theme.foreground)
                }
                RowLayout {
                    Layout.fillWidth: true
                    Layout.leftMargin: 18
                    Layout.rightMargin: 18
                    Layout.preferredHeight: win.body + 16
                    Label {
                        text: "127.0.0.1:" + backend.selectedPort
                        font.family: "monospace"
                        font.pixelSize: Math.max(11, win.body - 1)
                        color: win.colorOf("muted", theme.foreground)
                    }
                    Label {
                        visible: backend.selectedUser !== ""
                        text: "·  " + backend.selectedUser
                        font.pixelSize: Math.max(11, win.body - 1)
                        color: win.colorOf("muted", theme.foreground)
                    }
                    Item { Layout.fillWidth: true }
                    Label {
                        text: backend.selectedShort
                        font.pixelSize: Math.max(11, win.body - 1)
                        color: win.statusInk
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
