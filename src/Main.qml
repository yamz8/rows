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
    property string chosenTable: ""
    property int pickedRow: -1
    // copyRow and copyResult do not signal, so the click handler raises this
    // and the next result lowers it.
    property bool copied: false

    readonly property int safePageSize: backend.pageSize > 0 ? backend.pageSize : 100
    readonly property string filterText: backend.filter
    readonly property bool hasSchema: backend.schemaColumns && backend.schemaColumns.length > 0
    readonly property bool showFilter: resultPage === 2 || chosenTable !== "" || backend.openTableName !== "" || filterText !== ""
    readonly property bool showPager: resultPage === 2 || chosenTable !== "" || backend.openTableName !== "" || backend.totalRows >= 0
    readonly property bool hasNextPage: {
        const total = backend.totalRows
        const size = safePageSize
        if (total >= 0)
            return (backend.page + 1) * size < total
        const count = backend.rows ? backend.rows.length : 0
        return count >= size
    }
    readonly property string pageLabel: {
        const total = backend.totalRows
        const page = backend.page > 0 ? backend.page : 0
        const size = safePageSize
        if (total >= 0) {
            if (total === 0)
                return qsTr("%1–%2 of %3").arg(0).arg(0).arg(0)
            const start = Math.min(total, page * size + 1)
            const end = Math.min(total, (page + 1) * size)
            return qsTr("%1–%2 of %3").arg(start).arg(end).arg(total)
        }
        return qsTr("Page %1").arg(page + 1)
    }

    readonly property color statusInk: {
        const status = backend.selectedStatus
        if (status === "ready")
            return colorOf("green", theme.foreground)
        if (status === "checking")
            return colorOf("muted", theme.foreground)
        return colorOf("red", theme.foreground)
    }

    // A binding the field can follow without resetting the caret on every key.
    onFilterTextChanged: {
        if (filterField && filterField.text !== filterText)
            filterField.text = filterText
    }

    function runQuery() {
        if (!backend.running)
            backend.run(queryField.text)
    }

    function columnWidth(index) {
        let longest = String(backend.columns[index] || "").length
        const rows = backend.rows
        const count = rows ? Math.min(rows.length, 40) : 0
        for (let r = 0; r < count; ++r) {
            const cell = rows[r] && rows[r][index] !== undefined ? String(rows[r][index]) : ""
            if (cell.length > longest)
                longest = cell.length
        }
        return Math.min(320, Math.max(96, longest * 8 + 28))
    }

    // The backend owns the browse query, so this does not fill the editor.
    function openTable(index) {
        if (!backend.tables || index < 0 || index >= backend.tables.length)
            return
        tables.currentIndex = index
        chosenTable = backend.tables[index]
        pickedRow = -1
        backend.openTable(chosenTable)
    }

    // directions is a list parallel to names, or one bool shared by all of them.
    // A trailing number is the sort priority when more than one column is sorted.
    function sortMark(name, names, directions) {
        if (!names || names.length === undefined)
            return ""
        for (let i = 0; i < names.length; ++i) {
            if (String(names[i]) !== String(name))
                continue
            let ascending = true
            if (typeof directions === "boolean")
                ascending = directions
            else if (directions && directions.length !== undefined && i < directions.length)
                ascending = !!directions[i]
            const arrow = ascending ? " ↑" : " ↓"
            return names.length > 1 ? arrow + (i + 1) : arrow
        }
        return ""
    }

    function columnLine(entry) {
        if (!entry)
            return ""
        const name = entry.name !== undefined ? String(entry.name) : ""
        const type = entry.type !== undefined ? String(entry.type) : ""
        let text = name
        if (type !== "")
            text += "  " + type
        if (isNullable(entry.nullable))
            text += "  " + qsTr("nullable")
        return text
    }

    function isNullable(value) {
        if (value === true || value === 1)
            return true
        if (typeof value !== "string")
            return false
        const text = value.toLowerCase()
        return text === "yes" || text === "true" || text === "1"
    }

    function indexLine(entry) {
        if (!entry)
            return ""
        const name = entry.name !== undefined ? String(entry.name) : ""
        const columns = entry.columns
        let extra = ""
        if (typeof columns === "string")
            extra = columns
        else if (columns && columns.length !== undefined) {
            const parts = []
            for (let i = 0; i < columns.length; ++i)
                parts.push(String(columns[i]))
            extra = parts.join(", ")
        }
        return extra !== "" ? name + " (" + extra + ")" : name
    }

    function keyLine(entry) {
        if (!entry)
            return ""
        const column = entry.column !== undefined ? entry.column : ""
        const refTable = entry.refTable !== undefined ? entry.refTable : ""
        const refColumn = entry.refColumn !== undefined ? entry.refColumn : ""
        return qsTr("%1 references %2.%3").arg(column).arg(refTable).arg(refColumn)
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
    Shortcut { sequence: "Ctrl+E"; onActivated: backend.explain() }
    Shortcut { sequence: "Ctrl+."; onActivated: backend.cancel() }
    Shortcut { sequence: "Ctrl+R"; onActivated: backend.refresh() }
    Shortcut { sequence: "Ctrl+Up"; enabled: !help.opened; onActivated: backend.selected = Math.max(0, backend.selected - 1) }
    Shortcut { sequence: "Ctrl+Down"; enabled: !help.opened; onActivated: backend.selected = Math.min(backend.count() - 1, backend.selected + 1) }
    Shortcut { sequence: "Ctrl+Shift+Up"; enabled: !help.opened; onActivated: win.openTable(Math.max(0, tables.currentIndex - 1)) }
    Shortcut { sequence: "Ctrl+Shift+Down"; enabled: !help.opened; onActivated: win.openTable(tables.currentIndex < 0 ? 0 : Math.min(backend.tables.length - 1, tables.currentIndex + 1)) }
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
                        Layout.minimumHeight: 72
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
                            color: "transparent"
                            Rectangle {
                                anchors.fill: parent
                                radius: Math.min(4, theme.radius)
                                color: modelData === win.chosenTable ? theme.accent
                                     : tableMouse.containsMouse ? win.colorOf("selection", "transparent")
                                     : "transparent"
                                opacity: modelData === win.chosenTable ? 0.22 : 1
                            }
                            Label {
                                anchors.fill: parent
                                anchors.leftMargin: 10
                                anchors.rightMargin: 10
                                text: modelData
                                font.family: "monospace"
                                font.pixelSize: win.body
                                font.bold: modelData === win.chosenTable
                                elide: Text.ElideRight
                                verticalAlignment: Text.AlignVCenter
                                horizontalAlignment: Text.AlignLeft
                                color: theme.foreground
                            }
                            MouseArea {
                                id: tableMouse
                                anchors.fill: parent
                                hoverEnabled: true
                                onClicked: win.openTable(index)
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
                        Layout.minimumHeight: 88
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
                                    id: explainButton
                                    objectName: "explainButton"
                                    text: backend.explaining ? qsTr("Explaining...") : qsTr("Explain")
                                    enabled: backend.selectedReady && !backend.running && !backend.explaining && queryField.length > 0
                                    font.pixelSize: win.body
                                    Material.roundedScale: theme.radius
                                    focusPolicy: Qt.NoFocus
                                    onClicked: backend.explain()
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

                    TextArea {
                        id: explainArea
                        visible: backend.explainText !== ""
                        Layout.fillWidth: true
                        Layout.minimumHeight: 0
                        Layout.maximumHeight: visible ? 120 : 0
                        Layout.preferredHeight: visible ? Math.min(explainArea.contentHeight + explainArea.topPadding + explainArea.bottomPadding, 120) : 0
                        readOnly: true
                        wrapMode: TextEdit.Wrap
                        selectByMouse: true
                        text: backend.explainText
                        textFormat: TextEdit.PlainText
                        leftPadding: 10
                        rightPadding: 10
                        topPadding: 8
                        bottomPadding: 8
                        LayoutMirroring.enabled: false
                        horizontalAlignment: Text.AlignLeft
                        font.family: "monospace"
                        font.pixelSize: win.body
                        color: theme.foreground
                        background: Rectangle {
                            color: theme.light ? theme.background : win.colorOf("lighter_background", theme.background)
                            border.color: win.colorOf("selection", theme.foreground)
                            radius: theme.radius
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
                        id: schemaCard
                        visible: win.hasSchema
                        Layout.fillWidth: true
                        Layout.minimumHeight: 0
                        Layout.maximumHeight: visible ? 120 : 0
                        Layout.preferredHeight: visible ? Math.min(Math.max(win.body + 20, schemaBody.implicitHeight + 16), 120) : 0
                        radius: theme.radius
                        color: theme.light ? theme.background : win.colorOf("lighter_background", theme.background)
                        border.color: win.colorOf("selection", theme.foreground)
                        border.width: 1
                        clip: true

                        Flickable {
                            id: schemaFlick
                            anchors.fill: parent
                            anchors.margins: 8
                            contentWidth: width
                            contentHeight: schemaBody.implicitHeight
                            clip: true
                            boundsBehavior: Flickable.StopAtBounds
                            flickableDirection: Flickable.VerticalFlick

                            Column {
                                id: schemaBody
                                width: schemaFlick.width
                                spacing: 4

                                Repeater {
                                    model: backend.schemaColumns
                                    delegate: Label {
                                        required property var modelData
                                        width: schemaBody.width
                                        text: win.columnLine(modelData)
                                        wrapMode: Text.Wrap
                                        font.family: "monospace"
                                        font.pixelSize: Math.max(11, win.body - 1)
                                        color: theme.foreground
                                        horizontalAlignment: Text.AlignLeft
                                    }
                                }
                                Repeater {
                                    model: backend.schemaIndexes
                                    delegate: Label {
                                        required property var modelData
                                        width: schemaBody.width
                                        text: win.indexLine(modelData)
                                        wrapMode: Text.Wrap
                                        font.family: "monospace"
                                        font.pixelSize: Math.max(11, win.body - 1)
                                        font.bold: modelData && (modelData.unique === true || modelData.unique === 1)
                                        color: win.colorOf("muted", theme.foreground)
                                        horizontalAlignment: Text.AlignLeft
                                    }
                                }
                                Repeater {
                                    model: backend.schemaKeys
                                    delegate: Label {
                                        required property var modelData
                                        width: schemaBody.width
                                        text: win.keyLine(modelData)
                                        wrapMode: Text.Wrap
                                        font.pixelSize: Math.max(11, win.body - 1)
                                        color: win.colorOf("muted", theme.foreground)
                                        horizontalAlignment: Text.AlignLeft
                                    }
                                }
                            }

                            ScrollBar.vertical: ScrollBar {
                                policy: ScrollBar.AsNeeded
                                width: 6
                            }
                        }
                    }

                    Rectangle {
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        Layout.minimumHeight: 240
                        radius: theme.radius
                        color: theme.background
                        border.color: win.colorOf("selection", theme.foreground)
                        border.width: 1
                        clip: true

                        ColumnLayout {
                            anchors.fill: parent
                            spacing: 6

                            TextField {
                                id: filterField
                                objectName: "filter"
                                visible: win.showFilter
                                Layout.fillWidth: true
                                Layout.leftMargin: 8
                                Layout.rightMargin: 8
                                Layout.topMargin: visible ? 8 : 0
                                placeholderText: qsTr("Filter")
                                font.pixelSize: win.body
                                selectByMouse: true
                                color: theme.foreground
                                Material.roundedScale: theme.radius
                                onTextEdited: if (text !== backend.filter)
                                    backend.setFilter(text)
                            }

                            RowLayout {
                                visible: win.showPager
                                Layout.fillWidth: true
                                Layout.leftMargin: 8
                                Layout.rightMargin: 8
                                spacing: 8

                                Button {
                                    objectName: "previousButton"
                                    text: qsTr("Previous")
                                    enabled: backend.page > 0
                                    flat: true
                                    font.pixelSize: win.body
                                    Material.roundedScale: theme.radius
                                    focusPolicy: Qt.NoFocus
                                    onClicked: {
                                        win.pickedRow = -1
                                        backend.setPage(Math.max(0, backend.page - 1))
                                    }
                                }
                                Label {
                                    Layout.fillWidth: true
                                    text: win.pageLabel
                                    horizontalAlignment: Text.AlignHCenter
                                    verticalAlignment: Text.AlignVCenter
                                    elide: Text.ElideRight
                                    font.pixelSize: win.body
                                    color: theme.foreground
                                }
                                Button {
                                    objectName: "nextButton"
                                    text: qsTr("Next")
                                    enabled: win.hasNextPage
                                    flat: true
                                    font.pixelSize: win.body
                                    Material.roundedScale: theme.radius
                                    focusPolicy: Qt.NoFocus
                                    onClicked: {
                                        win.pickedRow = -1
                                        backend.setPage(backend.page + 1)
                                    }
                                }
                            }

                            Item {
                                Layout.fillWidth: true
                                Layout.fillHeight: true

                                ColumnLayout {
                                    anchors.fill: parent
                                    visible: win.resultPage === 2
                                    spacing: 0

                                    RowLayout {
                                        Layout.fillWidth: true
                                        Layout.leftMargin: 8
                                        Layout.rightMargin: 8
                                        Layout.topMargin: 4
                                        Layout.bottomMargin: 4
                                        spacing: 6

                                        Label {
                                            text: backend.openTableName !== "" ? backend.openTableName : qsTr("Result")
                                            font.bold: true
                                            font.family: backend.openTableName !== "" ? "monospace" : "sans-serif"
                                            font.pixelSize: win.body
                                            elide: Text.ElideRight
                                            Layout.fillWidth: true
                                            horizontalAlignment: Text.AlignLeft
                                        }
                                        Label {
                                            text: qsTr("%Ln rows", "", backend.rows.length)
                                            font.pixelSize: Math.max(11, win.body - 1)
                                            color: win.colorOf("muted", theme.foreground)
                                        }
                                        Button {
                                            objectName: "copyRowButton"
                                            text: qsTr("Copy row")
                                            enabled: win.pickedRow >= 0 && backend.rows && win.pickedRow < backend.rows.length
                                            flat: true
                                            font.pixelSize: win.body
                                            Material.roundedScale: theme.radius
                                            focusPolicy: Qt.NoFocus
                                            onClicked: {
                                                backend.copyRow(win.pickedRow)
                                                win.copied = true
                                            }
                                        }
                                        Button {
                                            objectName: "copyCsvButton"
                                            text: qsTr("CSV")
                                            flat: true
                                            font.pixelSize: win.body
                                            Material.roundedScale: theme.radius
                                            focusPolicy: Qt.NoFocus
                                            onClicked: {
                                                backend.copyResult("csv")
                                                win.copied = true
                                            }
                                        }
                                        Button {
                                            objectName: "copyJsonButton"
                                            text: qsTr("JSON")
                                            flat: true
                                            font.pixelSize: win.body
                                            Material.roundedScale: theme.radius
                                            focusPolicy: Qt.NoFocus
                                            onClicked: {
                                                backend.copyResult("json")
                                                win.copied = true
                                            }
                                        }
                                    }

                                    Rectangle {
                                        Layout.fillWidth: true
                                        Layout.preferredHeight: win.body + 14
                                        color: win.colorOf("selection", "transparent")
                                        clip: true

                                        Row {
                                            id: columnNames
                                            anchors.fill: parent
                                            spacing: 0
                                            Repeater {
                                                model: backend.columns
                                                Item {
                                                    required property string modelData
                                                    required property int index
                                                    readonly property string mark: win.sortMark(modelData, backend.sortColumns, backend.sortAscending)
                                                    width: win.columnWidth(index)
                                                    height: columnNames.height
                                                    Row {
                                                        anchors.fill: parent
                                                        anchors.leftMargin: 10
                                                        anchors.rightMargin: 8
                                                        spacing: 2
                                                        Label {
                                                            width: Math.max(24, parent.width - sortArrow.implicitWidth - 2)
                                                            height: parent.height
                                                            text: modelData
                                                            font.bold: true
                                                            font.family: "monospace"
                                                            font.pixelSize: Math.max(11, win.body - 1)
                                                            color: mark !== "" ? theme.accent : win.colorOf("muted", theme.foreground)
                                                            elide: Text.ElideRight
                                                            verticalAlignment: Text.AlignVCenter
                                                            horizontalAlignment: Text.AlignLeft
                                                        }
                                                        Label {
                                                            id: sortArrow
                                                            height: parent.height
                                                            text: mark
                                                            visible: mark !== ""
                                                            font.bold: true
                                                            font.family: "monospace"
                                                            font.pixelSize: Math.max(11, win.body - 1)
                                                            color: theme.accent
                                                            verticalAlignment: Text.AlignVCenter
                                                        }
                                                    }
                                                    Rectangle {
                                                        width: 1
                                                        height: parent.height
                                                        anchors.right: parent.right
                                                        color: win.colorOf("selection", theme.foreground)
                                                        visible: index < backend.columns.length - 1
                                                    }
                                                    MouseArea {
                                                        anchors.fill: parent
                                                        cursorShape: Qt.PointingHandCursor
                                                        onClicked: function (mouse) {
                                                            backend.toggleSort(modelData, mouse.modifiers & Qt.ShiftModifier)
                                                        }
                                                    }
                                                }
                                            }
                                        }
                                    }

                                    ListView {
                                        id: resultList
                                        objectName: "result"
                                        Layout.fillWidth: true
                                        Layout.fillHeight: true
                                        Layout.minimumHeight: 48
                                        clip: true
                                        model: backend.rows
                                        boundsBehavior: Flickable.StopAtBounds
                                        delegate: Rectangle {
                                            required property var modelData
                                            required property int index
                                            width: ListView.view.width
                                            height: Math.max(30, win.body + 14)
                                            color: index === win.pickedRow ? "transparent"
                                                 : rowMouse.containsMouse ? win.colorOf("selection", "transparent")
                                                 : index % 2 === 0 ? "transparent"
                                                 : win.colorOf("lighter_background", "transparent")
                                            Rectangle {
                                                anchors.fill: parent
                                                visible: index === win.pickedRow
                                                color: theme.accent
                                                opacity: 0.18
                                            }
                                            Row {
                                                anchors.fill: parent
                                                spacing: 0
                                                Repeater {
                                                    model: modelData
                                                    Item {
                                                        required property int index
                                                        required property var modelData
                                                        width: win.columnWidth(index)
                                                        height: parent.height
                                                        Label {
                                                            objectName: index === 0 ? "cell" : ""
                                                            anchors.fill: parent
                                                            anchors.leftMargin: 10
                                                            anchors.rightMargin: 16
                                                            text: modelData
                                                            font.family: "monospace"
                                                            font.pixelSize: win.body
                                                            color: theme.foreground
                                                            elide: Text.ElideRight
                                                            verticalAlignment: Text.AlignVCenter
                                                            horizontalAlignment: Text.AlignLeft
                                                        }
                                                        Rectangle {
                                                            width: 1
                                                            height: parent.height
                                                            anchors.right: parent.right
                                                            color: win.colorOf("selection", theme.foreground)
                                                            visible: index < backend.columns.length - 1
                                                        }
                                                    }
                                                }
                                            }
                                            MouseArea {
                                                id: rowMouse
                                                anchors.fill: parent
                                                hoverEnabled: true
                                                onClicked: win.pickedRow = win.pickedRow === index ? -1 : index
                                            }
                                        }
                                    }

                                    Rectangle {
                                        id: inspector
                                        Layout.fillWidth: true
                                        visible: win.pickedRow >= 0 && backend.rows && win.pickedRow < backend.rows.length
                                        Layout.preferredHeight: visible ? Math.min(220, columnView.implicitHeight + 28) : 0
                                        Layout.maximumHeight: 220
                                        color: win.colorOf("lighter_background", theme.background)
                                        border.color: win.colorOf("selection", theme.foreground)
                                        border.width: visible ? 1 : 0
                                        clip: true

                                        Flickable {
                                            anchors.fill: parent
                                            anchors.margins: 12
                                            contentWidth: width
                                            contentHeight: columnView.implicitHeight
                                            clip: true
                                            boundsBehavior: Flickable.StopAtBounds
                                            flickableDirection: Flickable.VerticalFlick

                                            Column {
                                                id: columnView
                                                width: parent.width
                                                spacing: 6
                                                Label {
                                                    text: qsTr("Row %1").arg(win.pickedRow + 1 + Math.max(0, backend.page) * win.safePageSize)
                                                    font.bold: true
                                                    font.pixelSize: win.body
                                                    color: theme.accent
                                                    horizontalAlignment: Text.AlignLeft
                                                }
                                                Repeater {
                                                    model: backend.columns
                                                    delegate: Row {
                                                        required property string modelData
                                                        required property int index
                                                        width: columnView.width
                                                        spacing: 12
                                                        Label {
                                                            width: Math.min(140, parent.width * 0.32)
                                                            text: modelData
                                                            font.family: "monospace"
                                                            font.pixelSize: Math.max(11, win.body - 1)
                                                            color: win.colorOf("muted", theme.foreground)
                                                            elide: Text.ElideRight
                                                            horizontalAlignment: Text.AlignLeft
                                                        }
                                                        Label {
                                                            width: Math.max(0, parent.width - 152)
                                                            text: {
                                                                const row = backend.rows && win.pickedRow >= 0 ? backend.rows[win.pickedRow] : null
                                                                return row ? row[index] : ""
                                                            }
                                                            wrapMode: Text.Wrap
                                                            font.family: "monospace"
                                                            font.pixelSize: win.body
                                                            color: theme.foreground
                                                            horizontalAlignment: Text.AlignLeft
                                                        }
                                                    }
                                                }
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
                        visible: win.copied
                        text: qsTr("Copied.")
                        font.pixelSize: Math.max(11, win.body - 1)
                        color: win.colorOf("green", theme.foreground)
                    }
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
                    { keys: "Ctrl+E", action: qsTr("Explain the query") },
                    { keys: "Ctrl+.", action: qsTr("Cancel the query") },
                    { keys: "Ctrl+R", action: qsTr("Refresh status") },
                    { keys: "Ctrl+Up / Ctrl+Down", action: qsTr("Previous or next database") },
                    { keys: "Ctrl+Shift+Up / Down", action: qsTr("Previous or next table") },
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

    Connections {
        target: backend
        function onSelectedChanged() {
            win.chosenTable = ""
            win.pickedRow = -1
            win.copied = false
        }
        function onResultChanged() {
            win.pickedRow = -1
            win.copied = false
        }
    }

    Component.onCompleted: {
        if (filterField && backend.filter)
            filterField.text = backend.filter
        queryField.forceActiveFocus()
        if (backend.draft !== "") {
            queryField.text = backend.draft
            queryField.cursorPosition = queryField.length
        }
    }
}
