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
    // The theme's muted is a border color on most palettes, too faint to read
    // as text. Secondary text is the foreground, stepped back.
    readonly property color dim: Qt.rgba(theme.foreground.r, theme.foreground.g, theme.foreground.b, 0.62)
    readonly property color line: colorOf("selection", theme.foreground)
    readonly property string chosenTable: backend.openTableName
    // Sorting and filtering rewrite the query of an open SQL table. A typed
    // query, a Redis key, or a collection has nothing for them to rewrite.
    readonly property bool canBrowse: backend.openTableName !== "" && backend.selectedKind === "tables"
    property int pickedRow: -1
    // copyRow and copyResult do not signal, so the click handler raises this
    // and the next result lowers it.
    property bool copied: false
    property string saveNote: ""
    property bool saveOk: false

    readonly property int safePageSize: backend.pageSize > 0 ? backend.pageSize : 100
    readonly property string filterText: backend.filter
    readonly property bool hasSchema: backend.schemaColumns && backend.schemaColumns.length > 0
    property bool filterAsked: false
    // An empty filter field is not part of the window. It appears when asked,
    // or while a filter is already narrowing the table.
    readonly property bool showFilter: canBrowse && (filterAsked || filterText !== "")
    readonly property bool showPager: canBrowse && (backend.page > 0 || hasNextPage)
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
            return dim
        return colorOf("red", theme.foreground)
    }

    // A binding the field can follow without resetting the caret on every key.
    onFilterTextChanged: {
        if (filterField && filterField.text !== filterText)
            filterField.text = filterText
    }

    // What Run and Explain use. A typed query wins. An empty box uses the query
    // that loaded the open table, not the SELECT 1 hint.
    readonly property string queryText: {
        const typed = queryField.text.trim()
        return typed !== "" ? queryField.text : backend.tableQuery
    }
    // The last table query written into the box. A different text is the user's.
    property string followedQuery: ""

    function followTableQuery() {
        const next = backend.tableQuery || ""
        const current = queryField.text
        if (current !== "" && current !== followedQuery)
            return
        followedQuery = next
        if (current === next)
            return
        queryField.text = next
        queryField.cursorPosition = queryField.length
    }

    function runQuery() {
        if (!backend.running)
            backend.run(queryText)
    }

    function explainQuery() {
        if (queryText !== "")
            backend.explain(queryText)
    }

    // Measured once per result, from the names, the types under them, and
    // the first rows, rather than once per cell.
    readonly property var columnWidths: {
        const columns = backend.columns
        const rows = backend.rows
        const count = rows ? Math.min(rows.length, 40) : 0
        const glyph = Math.ceil(body * 0.62)
        const widths = []
        for (let c = 0; c < columns.length; ++c) {
            let longest = Math.max(String(columns[c]).length + 3, columnType(columns[c]).length)
            for (let r = 0; r < count; ++r) {
                const cell = rows[r] && rows[r][c] !== undefined ? String(rows[r][c]) : ""
                if (cell.length > longest)
                    longest = cell.length
            }
            widths.push(Math.min(360, Math.max(72, longest * glyph + 30)))
        }
        return widths
    }
    readonly property real gridWidth: {
        let total = 0
        for (let i = 0; i < columnWidths.length; ++i)
            total += columnWidths[i]
        return total
    }

    function columnWidth(index) {
        const width = columnWidths[index]
        return width === undefined ? 96 : width
    }

    function openTable(index) {
        if (!backend.tables || index < 0 || index >= backend.tables.length)
            return
        tables.positionViewAtIndex(index, ListView.Contain)
        pickedRow = -1
        backend.openTable(backend.tables[index])
    }

    // Counted from the open table, not from the list's own idea of a current
    // row, which a new list resets.
    function stepTable(by) {
        const at = backend.tables ? backend.tables.indexOf(chosenTable) : -1
        openTable(at < 0 ? (by > 0 ? 0 : backend.tables.length - 1) : at + by)
    }

    function markCopied() {
        copied = true
        saveNote = ""
    }

    function copyPickedRow() {
        if (pickedRow < 0 || !backend.rows || pickedRow >= backend.rows.length)
            return
        backend.copyRow(pickedRow)
        markCopied()
    }

    function askFilter() {
        if (!canBrowse)
            return
        filterAsked = true
        if (filterField)
            filterField.forceActiveFocus()
    }

    // The dialog asks for a path. csv and json are both offered there; the
    // shortcut only chooses which name to suggest.
    function saveAs(format, title) {
        copied = false
        saveNote = ""
        backend.saveResult(format, title)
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

    function columnType(name) {
        const columns = backend.schemaColumns
        if (!columns)
            return ""
        for (let i = 0; i < columns.length; ++i) {
            const entry = columns[i]
            if (!entry || String(entry.name) !== String(name))
                continue
            return entry.type !== undefined ? String(entry.type) : ""
        }
        return ""
    }

    // Indexes and foreign keys, as one quiet line. Column types sit under the
    // names, so this line does not repeat them.
    readonly property string schemaNote: {
        const parts = []
        const indexes = backend.schemaIndexes
        if (indexes) {
            for (let i = 0; i < indexes.length; ++i) {
                const line = indexLine(indexes[i])
                if (line !== "")
                    parts.push(line)
            }
        }
        const keys = backend.schemaKeys
        if (keys) {
            for (let i = 0; i < keys.length; ++i) {
                const line = keyLine(keys[i])
                if (line !== "")
                    parts.push(line)
            }
        }
        return parts.join("   ·   ")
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
        backend.recheck()

    Shortcut { sequence: "Ctrl+Return"; onActivated: runQuery() }
    Shortcut { sequence: "Ctrl+Enter"; onActivated: runQuery() }
    Shortcut { sequence: "Ctrl+E"; onActivated: explainQuery() }
    Shortcut { sequence: "Ctrl+."; onActivated: backend.cancel() }
    Shortcut { sequence: "Ctrl+R"; onActivated: backend.refresh() }
    Shortcut { sequence: "Ctrl+Up"; enabled: !help.opened; onActivated: backend.selected = Math.max(0, backend.selected - 1) }
    Shortcut { sequence: "Ctrl+Down"; enabled: !help.opened; onActivated: backend.selected = Math.min(backend.count() - 1, backend.selected + 1) }
    Shortcut { sequence: "Ctrl+Shift+Up"; enabled: !help.opened; onActivated: win.stepTable(-1) }
    Shortcut { sequence: "Ctrl+F"; enabled: !help.opened; onActivated: askFilter() }
    Shortcut { sequence: "Ctrl+Shift+C"; enabled: !help.opened && pickedRow >= 0; onActivated: copyPickedRow() }
    Shortcut { sequence: "Ctrl+S"; enabled: !help.opened && (backend.columns.length > 0 || backend.rows.length > 0); onActivated: win.saveAs("csv", qsTr("Save CSV")) }
    Shortcut { sequence: "Ctrl+Shift+S"; enabled: !help.opened && (backend.columns.length > 0 || backend.rows.length > 0); onActivated: win.saveAs("json", qsTr("Save JSON")) }
    Shortcut { sequence: "Ctrl+Shift+Down"; enabled: !help.opened; onActivated: win.stepTable(1) }
    // The plan stays up until it is dismissed or the next query replaces it.
    Shortcut { sequence: "Escape"; enabled: !help.opened && backend.explainText !== ""; onActivated: backend.clearExplain() }
    Shortcut { sequence: "F1"; onActivated: help.opened ? help.close() : help.open() }
    Shortcut { sequence: "Ctrl+?"; onActivated: help.opened ? help.close() : help.open() }
    Shortcut { sequence: "Ctrl+Q"; onActivated: Qt.quit() }
    Shortcut { sequence: "Ctrl+W"; onActivated: win.close() }

    Item {
        anchors.fill: parent
        LayoutMirroring.enabled: win.rightToLeft
        LayoutMirroring.childrenInherit: true

        RowLayout {
            anchors.fill: parent
            spacing: 0

            Rectangle {
                Layout.preferredWidth: 248
                Layout.fillHeight: true
                color: win.colorOf("lighter_background", theme.background)

                ColumnLayout {
                    anchors.fill: parent
                    anchors.margins: 12
                    spacing: 8

                    Label {
                        text: qsTr("Databases")
                        font.pixelSize: Math.max(11, win.body - 1)
                        color: win.dim
                        elide: Text.ElideRight
                        Layout.fillWidth: true
                        horizontalAlignment: Text.AlignLeft
                    }

                    ListView {
                        id: list
                        objectName: "list"
                        Layout.fillWidth: true
                        Layout.preferredHeight: backend.count() * Math.max(34, win.body + 14)
                        Layout.maximumHeight: 280
                        clip: true
                        spacing: 2
                        model: backend
                        currentIndex: backend.selected
                        boundsBehavior: Flickable.StopAtBounds
                        delegate: Item {
                            required property int index
                            required property string engineId
                            required property string name
                            required property string shortStatus
                            required property string status
                            // ListView's attached properties exist on the delegate
                            // alone. Read from a child they are always false.
                            readonly property bool current: ListView.isCurrentItem
                            width: ListView.view.width
                            height: Math.max(34, win.body + 14)
                            objectName: "engine-" + engineId

                            Rectangle {
                                anchors.fill: parent
                                radius: Math.min(4, theme.radius)
                                color: current || cardMouse.containsMouse
                                       ? win.colorOf("selection", "transparent") : "transparent"
                                opacity: current ? 1 : 0.65
                            }
                            Rectangle {
                                visible: current
                                anchors.left: parent.left
                                anchors.verticalCenter: parent.verticalCenter
                                width: 3
                                height: parent.height - 14
                                radius: Math.min(2, theme.radius)
                                color: theme.accent
                            }
                            RowLayout {
                                anchors.fill: parent
                                anchors.leftMargin: 10
                                anchors.rightMargin: 10
                                spacing: 8
                                Label {
                                    text: name
                                    font.pixelSize: win.body
                                    font.bold: current
                                    color: status === "ready" || current ? theme.foreground : win.dim
                                    elide: Text.ElideRight
                                    Layout.fillWidth: true
                                    horizontalAlignment: Text.AlignLeft
                                }
                                // Most of the six are not running on any one machine, and
                                // that is not an error. Only what is up gets a color here;
                                // the selected one says what is wrong beside its name.
                                Rectangle {
                                    visible: status === "ready"
                                    Layout.preferredWidth: 6
                                    Layout.preferredHeight: 6
                                    radius: 3
                                    color: win.colorOf("green", theme.accent)
                                }
                                Label {
                                    text: shortStatus
                                    font.pixelSize: Math.max(11, win.body - 2)
                                    color: win.dim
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
                        color: win.line
                        visible: backend.selectedReady
                    }

                    Label {
                        visible: backend.selectedReady
                        text: win.kindTitle()
                        font.pixelSize: Math.max(11, win.body - 1)
                        color: win.dim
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
                        ScrollBar.vertical: ScrollBar { }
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
                                color: modelData === win.chosenTable || tableMouse.containsMouse
                                       ? win.colorOf("selection", "transparent") : "transparent"
                                opacity: modelData === win.chosenTable ? 1 : 0.65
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
                        Layout.alignment: Qt.AlignTop
                        font.pixelSize: win.body
                        color: win.dim
                        horizontalAlignment: Text.AlignLeft
                    }
                    Label {
                        visible: backend.selectedReady && !backend.tablesLoaded
                        text: qsTr("Checking...")
                        font.pixelSize: win.body
                        color: win.dim
                    }
                    // With no table list to take the height, this keeps the
                    // databases at the top instead of adrift in the middle.
                    Item {
                        visible: !backend.selectedReady
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                    }
                    Label {
                        objectName: "hint"
                        Layout.fillWidth: true
                        text: "F1  " + qsTr("Shortcuts")
                        font.pixelSize: Math.max(11, win.body - 1)
                        color: hintMouse.containsMouse ? theme.foreground : win.dim
                        elide: Text.ElideRight
                        horizontalAlignment: Text.AlignLeft
                        MouseArea {
                            id: hintMouse
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: help.open()
                        }
                    }
                }
            }

            Rectangle {
                Layout.preferredWidth: 1
                Layout.fillHeight: true
                color: win.line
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
                            text: backend.openTableName !== "" ? backend.openTableName : backend.selectedName
                            font.pixelSize: backend.openTableName !== "" ? win.body + 6 : win.body + 8
                            font.bold: true
                            font.family: backend.openTableName !== "" ? "monospace" : "sans-serif"
                            elide: Text.ElideRight
                            Layout.fillWidth: true
                            horizontalAlignment: Text.AlignLeft
                        }
                        Label {
                            visible: win.resultPage === 2
                            text: qsTr("%Ln rows", "", backend.rows.length)
                            font.pixelSize: Math.max(11, win.body - 1)
                            color: win.dim
                        }
                        Label {
                            text: backend.openTableName !== "" ? backend.selectedName + "  ·  " + backend.selectedPort
                                                               : "127.0.0.1:" + backend.selectedPort
                            font.pixelSize: Math.max(11, win.body - 1)
                            font.family: "monospace"
                            color: win.dim
                        }
                        Label {
                            visible: !backend.selectedReady
                            text: backend.selectedShort
                            font.pixelSize: Math.max(11, win.body - 1)
                            color: win.statusInk
                        }
                        Label {
                            visible: win.copied
                            text: qsTr("Copied.")
                            font.pixelSize: Math.max(11, win.body - 1)
                            color: win.colorOf("green", theme.foreground)
                        }
                        Label {
                            visible: win.saveNote !== ""
                            text: win.saveNote
                            font.pixelSize: Math.max(11, win.body - 1)
                            color: win.saveOk ? win.colorOf("green", theme.foreground)
                                              : win.colorOf("red", theme.foreground)
                            elide: Text.ElideRight
                            Layout.maximumWidth: 220
                        }
                    }

                    Rectangle {
                        Layout.fillWidth: true
                        Layout.minimumHeight: Math.max(40, runButton.implicitHeight + 8)
                        Layout.preferredHeight: Math.min(140, Math.max(runButton.implicitHeight + 8, queryField.contentHeight + 16))
                        radius: theme.radius
                        color: theme.light ? theme.background : win.colorOf("lighter_background", theme.background)
                        border.color: queryField.activeFocus ? theme.accent : win.colorOf("selection", theme.foreground)
                        border.width: 1
                        clip: true

                        RowLayout {
                            anchors.fill: parent
                            anchors.leftMargin: 10
                            anchors.rightMargin: 8
                            anchors.topMargin: 4
                            anchors.bottomMargin: 4
                            spacing: 8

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
                                    leftPadding: 0
                                    rightPadding: 0
                                    LayoutMirroring.enabled: false
                                    horizontalAlignment: Text.AlignLeft
                                    font.family: "monospace"
                                    font.pixelSize: win.body
                                    color: theme.foreground
                                    background: null
                                }
                                Label {
                                    anchors.left: parent.left
                                    anchors.right: parent.right
                                    anchors.top: parent.top
                                    anchors.topMargin: 4
                                    visible: queryField.length === 0
                                    enabled: false
                                    wrapMode: Text.Wrap
                                    text: backend.tableQuery !== "" ? backend.tableQuery : backend.selectedExample
                                    color: win.dim
                                    font: queryField.font
                                }
                            }
                            Label {
                                visible: backend.running || backend.explaining
                                text: backend.running ? qsTr("Running...") : qsTr("Explaining...")
                                font.pixelSize: win.body
                                color: win.dim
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
                                enabled: backend.selectedReady && !backend.running && win.queryText !== ""
                                font.pixelSize: win.body
                                font.bold: true
                                Material.roundedScale: theme.radius
                                focusPolicy: Qt.NoFocus
                                onClicked: win.runQuery()
                                leftPadding: 18
                                rightPadding: 18
                                // Drawn here rather than by Material, whose fill is a shader
                                // effect: it follows the theme's accent exactly, and it is
                                // there under the software renderer too.
                                background: Rectangle {
                                    implicitWidth: 64
                                    implicitHeight: 34
                                    radius: theme.radius
                                    color: !runButton.enabled ? win.colorOf("selection", theme.background)
                                         : runButton.down ? Qt.darker(theme.accent, 1.2)
                                         : runButton.hovered ? Qt.lighter(theme.accent, 1.1) : theme.accent
                                }
                                contentItem: Label {
                                    text: runButton.text
                                    font: runButton.font
                                    color: runButton.enabled ? theme.accentForeground : win.dim
                                    horizontalAlignment: Text.AlignHCenter
                                    verticalAlignment: Text.AlignVCenter
                                }
                            }
                        }
                    }

                    // The plan scrolls in its own panel, so a long one neither takes
                    // the window from the rows nor gets cut off mid-line.
                    ScrollView {
                        id: explainPanel
                        visible: backend.explainText !== ""
                        Layout.fillWidth: true
                        Layout.preferredHeight: visible ? Math.min(explainArea.implicitHeight, 168) : 0
                        clip: true
                        background: Rectangle {
                            color: theme.light ? theme.background : win.colorOf("lighter_background", theme.background)
                            border.color: win.line
                            radius: theme.radius
                        }
                        TextArea {
                            id: explainArea
                            objectName: "explain"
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
                            background: null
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

                    Label {
                        visible: win.schemaNote !== ""
                        Layout.fillWidth: true
                        text: win.schemaNote
                        wrapMode: Text.Wrap
                        maximumLineCount: 2
                        elide: Text.ElideRight
                        font.pixelSize: Math.max(11, win.body - 1)
                        color: win.dim
                        horizontalAlignment: Text.AlignLeft
                    }

                    Item {
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        Layout.minimumHeight: 200
                        clip: true

                        ColumnLayout {
                            anchors.fill: parent
                            spacing: 6

                            // A plain field, in the query box's own shape. Material's
                            // outlined one is twice the height and floats its label
                            // out of this panel.
                            TextField {
                                id: filterField
                                objectName: "filter"
                                visible: win.showFilter
                                Layout.fillWidth: true
                                Layout.preferredHeight: Math.max(34, win.body + 20)
                                font.pixelSize: win.body
                                selectByMouse: true
                                color: theme.foreground
                                leftPadding: 10
                                rightPadding: 10
                                topPadding: 0
                                bottomPadding: 0
                                verticalAlignment: TextInput.AlignVCenter
                                background: Rectangle {
                                    radius: theme.radius
                                    color: theme.light ? theme.background : win.colorOf("lighter_background", theme.background)
                                    border.color: filterField.activeFocus ? theme.accent : win.line
                                    border.width: 1
                                    Label {
                                        anchors.fill: parent
                                        anchors.leftMargin: 10
                                        anchors.rightMargin: 10
                                        visible: filterField.length === 0
                                        text: qsTr("Filter")
                                        font: filterField.font
                                        color: win.dim
                                        verticalAlignment: Text.AlignVCenter
                                        horizontalAlignment: Text.AlignLeft
                                        elide: Text.ElideRight
                                    }
                                }
                                onTextEdited: if (text !== backend.filter)
                                    backend.setFilter(text)
                                onVisibleChanged: if (visible && win.filterAsked)
                                    forceActiveFocus()
                                Keys.onEscapePressed: {
                                    text = ""
                                    backend.setFilter("")
                                    win.filterAsked = false
                                    queryField.forceActiveFocus()
                                }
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

                                    // A table wider than the window scrolls sideways, names
                                    // and rows together. Up and down stays with the list.
                                    Flickable {
                                        id: grid
                                        objectName: "grid"
                                        Layout.fillWidth: true
                                        Layout.fillHeight: true
                                        Layout.minimumHeight: 48
                                        clip: true
                                        contentWidth: Math.max(width, win.gridWidth)
                                        contentHeight: height
                                        flickableDirection: Flickable.HorizontalFlick
                                        boundsBehavior: Flickable.StopAtBounds
                                        ScrollBar.horizontal: ScrollBar { }
                                        // The first column is at the right in a right-to-left
                                        // language, so that is where a wide table starts.
                                        onContentWidthChanged: contentX = win.rightToLeft ? contentWidth - width : 0

                                        ColumnLayout {
                                            width: grid.contentWidth
                                            height: grid.height
                                            spacing: 0

                                            Rectangle {
                                                Layout.fillWidth: true
                                                Layout.preferredHeight: win.hasSchema ? win.body * 2 + 12 : win.body + 14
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
                                                            readonly property string mark: win.canBrowse ? win.sortMark(modelData, backend.sortColumns, backend.sortAscending) : ""
                                                        objectName: "column-" + modelData
                                                            width: win.columnWidth(index)
                                                            height: columnNames.height
                                                            Column {
                                                                anchors.left: parent.left
                                                                anchors.right: parent.right
                                                                anchors.verticalCenter: parent.verticalCenter
                                                                anchors.leftMargin: 10
                                                                anchors.rightMargin: 8
                                                                spacing: 0
                                                                Row {
                                                                    width: parent.width
                                                                    spacing: 4
                                                                    Label {
                                                                        width: Math.max(24, parent.width - sortArrow.implicitWidth - 4)
                                                                        text: modelData
                                                                        font.bold: true
                                                                        font.family: "monospace"
                                                                        font.pixelSize: Math.max(11, win.body - 1)
                                                                        color: mark !== "" ? theme.accent : win.dim
                                                                        elide: Text.ElideRight
                                                                        horizontalAlignment: Text.AlignLeft
                                                                    }
                                                                    Label {
                                                                        id: sortArrow
                                                                        text: mark
                                                                        visible: mark !== ""
                                                                        font.bold: true
                                                                        font.family: "monospace"
                                                                        font.pixelSize: Math.max(11, win.body - 1)
                                                                        color: theme.accent
                                                                    }
                                                                }
                                                                Label {
                                                                    width: parent.width
                                                                    visible: win.columnType(modelData) !== ""
                                                                    text: win.columnType(modelData)
                                                                    font.family: "monospace"
                                                                    font.pixelSize: Math.max(11, win.body - 3)
                                                                    color: win.dim
                                                                    elide: Text.ElideRight
                                                                    horizontalAlignment: Text.AlignLeft
                                                                }
                                                            }
                                                            MouseArea {
                                                                anchors.fill: parent
                                                                enabled: win.canBrowse
                                                                cursorShape: win.canBrowse ? Qt.PointingHandCursor : Qt.ArrowCursor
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
                                                clip: true
                                                model: backend.rows
                                                boundsBehavior: Flickable.StopAtBounds
                                                delegate: Rectangle {
                                                    required property var modelData
                                                    required property int index
                                                    objectName: "row-" + index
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
                                        }
                                    }

                                    Rectangle {
                                        id: inspector
                                        objectName: "inspector"
                                        Layout.fillWidth: true
                                        visible: win.pickedRow >= 0 && backend.rows && win.pickedRow < backend.rows.length
                                        Layout.preferredHeight: visible ? Math.min(220, columnView.implicitHeight + 28) : 0
                                        Layout.maximumHeight: 220
                                        color: win.colorOf("lighter_background", theme.background)
                                        border.color: win.line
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
                                                            color: win.dim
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
                                    width: Math.min(parent.width - 48, win.resultPage === 1 ? 720 : 420)
                                    spacing: 8
                                    visible: win.resultPage === 0 || win.resultPage === 1
                                    Label {
                                        readonly property bool block: win.resultPage === 1 && backend.error.indexOf("\n") >= 0
                                        // The block is as wide as its longest line, measured from the
                                        // text rather than from the label's own size, which depends on
                                        // this width.
                                        readonly property int longest: {
                                            let most = 0
                                            const lines = backend.error.split("\n")
                                            for (let i = 0; i < lines.length; ++i)
                                                most = Math.max(most, lines[i].length)
                                            return most
                                        }
                                        width: block ? Math.min(parent.width, Math.ceil(longest * errorMetrics.averageCharacterWidth) + 4)
                                                     : parent.width
                                        FontMetrics {
                                            id: errorMetrics
                                            font.family: "monospace"
                                            font.pixelSize: win.body
                                        }
                                        x: (parent.width - width) / 2
                                        horizontalAlignment: block ? Text.AlignLeft : Text.AlignHCenter
                                        LayoutMirroring.enabled: false
                                        text: win.resultPage === 1 ? backend.error
                                            : backend.selectedReady ? qsTr("No result yet") : backend.selectedShort
                                        // Unwrapped, so the block's width is its longest line and the
                                        // caret stays under the column it points at.
                                        wrapMode: block ? Text.NoWrap : Text.Wrap
                                        clip: block
                                        // A client's error points at a column with a caret, which
                                        // only lines up in the fixed-width type it was written for.
                                        font.family: block ? "monospace" : "sans-serif"
                                        font.pixelSize: win.resultPage === 1 ? win.body : win.body + 2
                                        font.bold: win.resultPage !== 1
                                        color: win.resultPage === 1 ? win.colorOf("red", theme.foreground) : theme.foreground
                                    }
                                    Label {
                                        width: parent.width
                                        objectName: "detail"
                                        horizontalAlignment: Text.AlignHCenter
                                        visible: win.resultPage === 0
                                        text: backend.selectedReady ? qsTr("Run a query, or pick a table.") : backend.selectedDetail
                                        wrapMode: Text.Wrap
                                        font.pixelSize: win.body
                                        color: win.dim
                                    }
                                }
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
        // Material dims with a pale grey, which washes a dark theme out.
        Overlay.modal: Rectangle {
            color: Qt.rgba(0, 0, 0, theme.light ? 0.25 : 0.55)
        }
        background: Rectangle {
            color: theme.background
            border.color: win.line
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
                    { keys: "Ctrl+F", action: qsTr("Filter the rows") },
                    { keys: "Ctrl+Shift+C", action: qsTr("Copy row") },
                    { keys: "Ctrl+S", action: qsTr("Save the result as CSV") },
                    { keys: "Ctrl+Shift+S", action: qsTr("Save the result as JSON") },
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
            win.pickedRow = -1
            win.copied = false
            win.saveNote = ""
            win.saveOk = false
            win.filterAsked = false
        }
        function onResultChanged() {
            win.pickedRow = -1
            win.copied = false
            win.saveNote = ""
            win.saveOk = false
        }
        function onSaved() {
            win.copied = false
            win.saveOk = true
            win.saveNote = qsTr("Saved.")
        }
        function onSaveFailed() {
            win.copied = false
            win.saveOk = false
            win.saveNote = qsTr("Could not save the result.")
        }
        function onTableQueryChanged() {
            win.followTableQuery()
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
        followTableQuery()
    }
}
