pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Pane {
    id: pane

    required property ImageGenerationModel generation
    required property real uiScale
    required property bool enterToRun
    property real sidebarWidth: 250
    property bool projectOpen: !!generation.projectId
    signal sidebarWidthAdjusted(real width)
    signal openModelsRequested
    readonly property var availableModels: generation.models.filter(row => !row.error)
    readonly property string unavailableModels: generation.models.filter(row => row.error)
        .map(row => qsTr("%1 — %2").arg(row.label).arg(row.error)).join("\n")

    readonly property var config: generation.config
    readonly property string sizeKey: config.size ?? generation.defaultSize
    readonly property int sessionSteps: config.steps ?? generation.defaultSteps

    padding: 8 * uiScale
    onVisibleChanged: if (visible) generation.refresh()
    Component.onCompleted: if (visible) generation.refresh()

    function run(): void {
        if (submit.enabled && !generation.running) {
            generation.setConfig("model", models.currentValue)
            generation.setConfig("size", sizes.currentValue)
            generation.setConfig("device", device.currentText)
            generation.start(models.currentValue, prompt.text, sizes.row.width, sizes.row.height,
                             device.currentText, models.row.fixedSteps ? 0 : pane.sessionSteps)
        }
    }

    function openProject(): void {
        if (!generation.projectId)
            return
        projectOpen = true
        if (workspace.singlePane)
            Qt.callLater(() => backToProjects.forceActiveFocus())
    }

    component NewProjectButton: Button {
        id: button

        required property bool saved
        Layout.fillWidth: true
        Layout.minimumWidth: 0
        display: projectActions.iconOnly ? AbstractButton.IconOnly : AbstractButton.TextBesideIcon
        icon.source: saved ? "icons/new-chat.svg" : "icons/private-chat.svg"
        text: saved ? qsTr("New saved") : qsTr("New private")
        enabled: !pane.generation.projectBusy
        onClicked: {
            pane.generation.createProject(saved)
            pane.openProject()
        }
        RoundedToolTip {
            uiScale: pane.uiScale
            visible: button.display === AbstractButton.IconOnly && (button.hovered || button.visualFocus)
            text: button.text
        }
    }

    contentItem: ResizableSidebar {
        id: workspace
        uiScale: pane.uiScale
        preferredWidth: pane.sidebarWidth
        singlePane: width < 720 * pane.uiScale
        showDetail: pane.projectOpen && !!pane.generation.projectId
        onWidthAdjusted: width => pane.sidebarWidthAdjusted(width)

        sidebar: ColumnLayout {
            anchors.fill: parent
            spacing: 6 * pane.uiScale

            RowLayout {
                id: projectActions
                Layout.fillWidth: true
                readonly property bool iconOnly: width < 230 * pane.uiScale
                NewProjectButton {
                    id: newSaved
                    saved: true
                }
                NewProjectButton { saved: false }
            }

            SidebarList {
                id: projectList
                objectName: "imageProjectList"
                Layout.fillWidth: true
                Layout.fillHeight: true
                uiScale: pane.uiScale
                model: pane.generation.projects
                selectedKey: pane.generation.projectId
                currentIndex: pane.generation.projects.findIndex(project => project.key === selectedKey)
                settingsVisible: false
                showEntryTooltips: true
                onActivated: key => {
                    if (pane.generation.projectBusy)
                        return
                    pane.generation.selectProject(key)
                    if (pane.generation.projectId === key)
                        pane.openProject()
                }
                onMenuRequested: (key, label, position) => {
                    projectMenu.projectKey = key
                    projectMenu.projectName = label
                    projectMenu.popup(pane, projectList.mapToItem(pane, position))
                }
            }
            Button {
                visible: workspace.singlePane
                text: qsTr("Models Hub")
                onClicked: pane.openModelsRequested()
            }
        }

        detail: ScrollView {
            id: viewport
            anchors.fill: parent
            contentWidth: availableWidth
            ScrollBar.horizontal.policy: ScrollBar.AlwaysOff

            ColumnLayout {
                width: viewport.availableWidth
                height: Math.max(implicitHeight, viewport.availableHeight)
                spacing: 8 * pane.uiScale

                RowLayout {
                    Layout.fillWidth: true
                    ToolButton {
                        id: backToProjects
                        text: qsTr("Back")
                        icon.source: "icons/chevron-left.svg"
                        display: AbstractButton.IconOnly
                        Accessible.name: qsTr("Back to image projects")
                        visible: workspace.singlePane
                        onClicked: {
                            pane.projectOpen = false
                            if (projectList.currentIndex >= 0)
                                projectList.positionViewAtIndex(projectList.currentIndex, ListView.Contain)
                            Qt.callLater(() => {
                                if (projectList.currentIndex >= 0)
                                    projectList.forceActiveFocus()
                                else
                                    newSaved.forceActiveFocus()
                            })
                        }
                    }
                    Label {
                        text: pane.generation.projects.find(project => project.key === pane.generation.projectId)?.label
                              ?? qsTr("Image generation")
                        Layout.fillWidth: true
                        Layout.minimumWidth: 0
                        elide: Text.ElideRight
                        font.bold: true
                    }
                    Button {
                        text: qsTr("Save project")
                        visible: !pane.generation.privateProject && !!pane.generation.error
                        enabled: !pane.generation.projectBusy
                        onClicked: pane.generation.saveCurrentProject()
                    }
                    Button {
                        text: qsTr("Rename…")
                        enabled: !!pane.generation.projectId && !pane.generation.projectBusy
                        onClicked: {
                            projectName.text = pane.generation.projects.find(project => project.key === pane.generation.projectId)?.label ?? ""
                            renameDialog.open()
                        }
                    }
                    Button {
                        text: qsTr("Models Hub")
                        onClicked: pane.openModelsRequested()
                    }
                }

                Frame {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    Layout.minimumHeight: 75 * pane.uiScale
                    padding: 8 * pane.uiScale

                    Image {
                        anchors.fill: parent
                        source: pane.generation.imageUrl
                        fillMode: Image.PreserveAspectFit
                        asynchronous: true
                        cache: false
                        Accessible.name: pane.generation.complete ? qsTr("Generated image") : qsTr("Image preview")
                    }
                    Label {
                        anchors.centerIn: parent
                        width: parent.width
                        visible: pane.generation.imageUrl.toString().length === 0
                        text: qsTr("Generated images will appear here.")
                        wrapMode: Text.Wrap
                        horizontalAlignment: Text.AlignHCenter
                    }
                }

                Button {
                    id: historyToggle
                    visible: pane.generation.images.length > 0
                    checkable: true
                    checked: true
                    text: checked ? qsTr("Hide images (%1)").arg(pane.generation.images.length)
                                  : qsTr("Show images (%1)").arg(pane.generation.images.length)
                }

                ListView {
                    id: thumbnails
                    visible: historyToggle.visible && historyToggle.checked
                    Layout.fillWidth: true
                    Layout.preferredHeight: 92 * pane.uiScale
                    orientation: ListView.Horizontal
                    clip: true
                    spacing: 4 * pane.uiScale
                    model: pane.generation.images
                    currentIndex: pane.generation.selectedImage
                    onCurrentIndexChanged: if (currentIndex >= 0) positionViewAtIndex(currentIndex, ListView.Contain)
                    ScrollBar.horizontal: ScrollBar {}
                    delegate: ItemDelegate {
                        id: thumbnail
                        required property int index
                        required property url modelData
                        width: 110 * pane.uiScale
                        height: 80 * pane.uiScale
                        highlighted: index === pane.generation.selectedImage
                        enabled: !pane.generation.projectBusy
                        Accessible.name: qsTr("Image %1").arg(index + 1)
                        contentItem: Image {
                            source: thumbnail.modelData
                            fillMode: Image.PreserveAspectFit
                            asynchronous: true
                            cache: false
                        }
                        onClicked: pane.generation.selectImage(index)
                    }
                }

                RowLayout {
                    Layout.fillWidth: true
                    visible: pane.generation.complete
                    Label {
                        Layout.fillWidth: true
                        text: qsTr("%1 × %2 pixels").arg(pane.generation.sourceSize.width)
                                                        .arg(pane.generation.sourceSize.height)
                    }
                    Button {
                        text: qsTr("Open in viewer")
                        enabled: !pane.generation.projectBusy
                        onClicked: pane.generation.privateProject ? privateViewer.open() : pane.generation.openSelectedImage(false)
                    }
                    Button {
                        text: qsTr("Save As…")
                        enabled: !pane.generation.projectBusy && pane.generation.formats.length > 0
                        onClicked: exportDialog.open()
                    }
                }

                Label {
                    Layout.fillWidth: true
                    visible: text.length > 0
                    text: pane.generation.error || pane.generation.status ||
                        (models.count === 0 ? qsTr("Get a text-to-image model from Models Hub.") : "")
                    textFormat: Text.PlainText
                    wrapMode: Text.Wrap
                }

                Label {
                    Layout.fillWidth: true
                    visible: text.length > 0 && !pane.generation.running
                    text: pane.unavailableModels
                    textFormat: Text.PlainText
                    wrapMode: Text.Wrap
                }

                ProgressBar {
                    Layout.fillWidth: true
                    visible: pane.generation.running
                    indeterminate: pane.generation.progress < 0
                    value: Math.max(0, pane.generation.progress)
                    Accessible.name: pane.generation.status
                }

                Frame {
                    Layout.fillWidth: true
                    padding: 8 * pane.uiScale
                    ColumnLayout {
                        anchors.fill: parent
                        spacing: 8 * pane.uiScale
                        GridLayout {
                            Layout.fillWidth: true
                            columns: width < 565 * pane.uiScale ? 2 : 4
                            columnSpacing: 8 * pane.uiScale
                            rowSpacing: 4 * pane.uiScale
                            enabled: !!pane.generation.projectId && !pane.generation.projectBusy

                            Label { text: qsTr("Model") }
                            ComboBox {
                                id: models
                                Layout.fillWidth: true
                                Layout.minimumWidth: 0
                                model: pane.availableModels
                                textRole: "label"
                                valueRole: "key"
                                currentIndex: count > 0 ? Math.max(0, indexOfValue(selectedKey)) : -1
                                Accessible.name: qsTr("Image model")
                                readonly property string selectedKey: pane.config.model ?? ""
                                readonly property var row: currentIndex < 0 ? null : pane.availableModels[currentIndex]
                                onActivated: {
                                    pane.generation.setConfig("model", currentValue)
                                    if (row && !row.sizes.some(size => size.key === pane.sizeKey))
                                        pane.generation.setConfig("size", "")
                                }
                            }

                            Label { text: qsTr("Device") }
                            ComboBox {
                                id: device
                                Layout.fillWidth: true
                                Layout.minimumWidth: 0
                                model: models.row?.devices ?? []
                                currentIndex: model.length ? Math.max(0, model.indexOf(model.includes(pane.config.device) ? pane.config.device : models.row.device)) : -1
                                Accessible.name: qsTr("Generation device")
                                onActivated: pane.generation.setConfig("device", currentText)
                            }

                            Label { text: qsTr("Size") }
                            ComboBox {
                                id: sizes
                                Layout.fillWidth: true
                                Layout.minimumWidth: 0
                                model: models.row?.sizes ?? []
                                textRole: "label"
                                valueRole: "key"
                                currentIndex: count ? Math.max(0, indexOfValue(pane.sizeKey)) : -1
                                readonly property var row: currentIndex < 0 ? null : model[currentIndex]
                                onActivated: pane.generation.setConfig("size", currentValue)
                                Accessible.name: qsTr("Generation size")
                            }
                            Label { text: qsTr("Steps") }
                            ImageStepsControl {
                                steps: pane.sessionSteps
                                maximumSteps: pane.generation.maxSteps
                                effectiveSteps: models.row?.defaultSteps ?? 0
                                fixedSteps: models.row?.fixedSteps ?? false
                                onStepsEdited: steps => pane.generation.setConfig("steps", steps)
                            }
                        }

                        ScrollView {
                            Layout.fillWidth: true
                            Layout.preferredHeight: 86 * pane.uiScale
                            TextArea {
                                id: prompt
                                placeholderText: qsTr("Describe the image to generate")
                                Accessible.name: qsTr("Image prompt")
                                wrapMode: TextEdit.Wrap
                                text: pane.config.prompt ?? ""
                                onTextChanged: if (text !== (pane.config.prompt ?? ""))
                                    pane.generation.setConfig("prompt", text)
                                readOnly: pane.generation.running || !pane.generation.projectId
                                selectByMouse: true
                                Keys.onReturnPressed: event => {
                                    if ((event.modifiers & Qt.ControlModifier) ||
                                        (pane.enterToRun && event.modifiers === Qt.NoModifier)) {
                                        pane.run()
                                        event.accepted = true
                                    }
                                }
                            }
                        }

                        RowLayout {
                            Layout.fillWidth: true
                            Item { Layout.fillWidth: true }
                            Button {
                                text: qsTr("Unload model")
                                visible: pane.generation.modelLoaded
                                enabled: !pane.generation.projectBusy
                                onClicked: pane.generation.unload()
                            }
                            ToolButton {
                                id: submit
                                objectName: "runImageGeneration"
                                text: pane.generation.running
                                    ? (pane.generation.stopping ? qsTr("Stopping…") : qsTr("Cancel"))
                                    : (pane.generation.images.length ? qsTr("Regenerate") : qsTr("Run"))
                                icon.source: pane.generation.running ? "icons/stop.svg" : "icons/send.svg"
                                icon.width: 20 * pane.uiScale
                                icon.height: 20 * pane.uiScale
                                Accessible.name: text
                                enabled: pane.generation.running ? !pane.generation.stopping :
                                    !pane.generation.projectBusy && !!pane.generation.projectId && models.row !== null && prompt.text.trim().length > 0 &&
                                    sizes.row !== null
                                onClicked: pane.generation.running ? pane.generation.cancel() : pane.run()
                            }
                        }
                    }
                }
            }
        }
    }

    Menu {
        id: projectMenu
        objectName: "imageProjectContextMenu"
        property string projectKey
        property string projectName

        MenuItem {
            objectName: "copyImageProjectMenuItem"
            text: qsTr("Copy")
            onTriggered: pane.generation.copyProject(projectMenu.projectKey)
        }
        MenuItem {
            objectName: "deleteImageProjectMenuItem"
            text: qsTr("Delete")
            enabled: !pane.generation.projectBusy
            onTriggered: {
                deleteDialog.projectKey = projectMenu.projectKey
                deleteDialog.projectName = projectMenu.projectName
                deleteDialog.open()
            }
        }
    }

    Dialog {
        id: renameDialog
        title: qsTr("Rename image project")
        anchors.centerIn: parent
        modal: true
        standardButtons: Dialog.Ok | Dialog.Cancel
        onOpened: { projectName.forceActiveFocus(); projectName.selectAll() }
        onAccepted: pane.generation.renameProject(projectName.text)
        contentItem: TextField { id: projectName; maximumLength: 160; onAccepted: renameDialog.accept() }
    }

    Dialog {
        id: deleteDialog
        property string projectKey
        property string projectName
        title: qsTr("Delete image project?")
        width: Math.min(pane.width, 360 * pane.uiScale)
        anchors.centerIn: parent
        modal: true
        standardButtons: Dialog.Ok | Dialog.Cancel
        onAccepted: pane.generation.deleteProject(projectKey)
        contentItem: ScrollView {
            id: deleteProjectMessageView
            implicitHeight: deleteProjectMessage.implicitHeight
            contentWidth: Math.max(0, deleteDialog.width - deleteDialog.leftPadding - deleteDialog.rightPadding)
            contentHeight: deleteProjectMessage.implicitHeight
            ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
            clip: true

            Label {
                id: deleteProjectMessage
                width: deleteProjectMessageView.contentWidth
                text: qsTr("Delete “%1” and its generated images?").arg(deleteDialog.projectName)
                textFormat: Text.PlainText
                wrapMode: Text.Wrap
            }
        }
    }

    Dialog {
        id: privateViewer
        title: qsTr("Open private image in another app?")
        width: Math.min(pane.width, 420 * pane.uiScale)
        anchors.centerIn: parent
        modal: true
        standardButtons: Dialog.Ok | Dialog.Cancel
        onAccepted: pane.generation.openSelectedImage(true)
        contentItem: ScrollView {
            id: privateViewerMessageView
            implicitHeight: privateViewerMessage.implicitHeight
            contentWidth: Math.max(0, privateViewer.width - privateViewer.leftPadding - privateViewer.rightPadding)
            contentHeight: privateViewerMessage.implicitHeight
            ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
            clip: true

            Label {
                id: privateViewerMessage
                width: privateViewerMessageView.contentWidth
                text: qsTr("Gloriosus will create a temporary PNG. The image viewer may retain a copy or list the image in its recent files.")
                wrapMode: Text.Wrap
            }
        }
    }

    Dialog {
        id: exportDialog
        title: qsTr("Save As")
        modal: true
        anchors.centerIn: parent
        width: Math.min(pane.width, 420 * pane.uiScale)
        padding: 12 * pane.uiScale
        readonly property real ratio: pane.generation.sourceSize.width / Math.max(1, pane.generation.sourceSize.height)

        function resizeLocked(value: int, fromWidth: bool): void {
            const factor = fromWidth ? 1 / ratio : ratio
            const other = fromWidth ? exportHeight : exportWidth
            const edited = fromWidth ? exportWidth : exportHeight
            const limit = Math.min(edited.to, other.to / factor,
                                   Math.sqrt(pane.generation.exportPixelLimit / factor))
            edited.value = Math.max(1, Math.min(value, Math.floor(limit)))
            other.value = Math.max(1, Math.min(other.to, Math.round(edited.value * factor)))
            if (!pane.generation.validExportSize(exportWidth.value, exportHeight.value))
                other.value = Math.floor(pane.generation.exportPixelLimit / edited.value)
        }

        onAboutToShow: {
            locked.checked = true
            exportWidth.value = pane.generation.sourceSize.width
            exportHeight.value = pane.generation.sourceSize.height
            formats.currentIndex = formats.indexOfValue(pane.generation.defaultFormat)
            quality.value = 90
        }

        ColumnLayout {
            spacing: 8 * pane.uiScale
            GridLayout {
                columns: 2
                Layout.fillWidth: true
                Label { text: qsTr("Width (pixels)") }
                SpinBox {
                    id: exportWidth
                    Layout.fillWidth: true
                    from: 1
                    to: pane.generation.exportSideLimit
                    editable: true
                    Accessible.name: qsTr("Save width in pixels")
                    onValueModified: if (locked.checked) exportDialog.resizeLocked(value, true)
                }
                Label { text: qsTr("Height (pixels)") }
                SpinBox {
                    id: exportHeight
                    Layout.fillWidth: true
                    from: 1
                    to: pane.generation.exportSideLimit
                    editable: true
                    Accessible.name: qsTr("Save height in pixels")
                    onValueModified: if (locked.checked) exportDialog.resizeLocked(value, false)
                }
                Label { text: qsTr("Format") }
                ComboBox {
                    id: formats
                    Layout.fillWidth: true
                    model: pane.generation.formats
                    textRole: "label"
                    valueRole: "key"
                    Accessible.name: qsTr("Save format")
                    readonly property bool supportsQuality: currentIndex >= 0 &&
                        pane.generation.formats[currentIndex].quality
                }
                Label { visible: formats.supportsQuality; text: qsTr("Quality") }
                SpinBox {
                    id: quality
                    Layout.fillWidth: true
                    visible: formats.supportsQuality
                    from: 0
                    to: 100
                    editable: true
                    Accessible.name: qsTr("Save quality")
                }
            }
            CheckBox {
                id: locked
                text: qsTr("Lock aspect ratio")
                onToggled: if (checked) exportDialog.resizeLocked(exportWidth.value, true)
            }
            Label {
                Layout.fillWidth: true
                visible: !pane.generation.validExportSize(exportWidth.value, exportHeight.value)
                text: qsTr("Reduce the save dimensions to at most 32 megapixels.")
                wrapMode: Text.Wrap
            }
            Label {
                Layout.fillWidth: true
                visible: text.length > 0
                text: pane.generation.error
                textFormat: Text.PlainText
                wrapMode: Text.Wrap
            }
        }

        footer: DialogButtonBox {
            Button {
                text: qsTr("Cancel")
                DialogButtonBox.buttonRole: DialogButtonBox.RejectRole
            }
            Button {
                text: qsTr("Save As…")
                enabled: !pane.generation.exporting && formats.currentIndex >= 0 && pane.generation.complete &&
                    pane.generation.validExportSize(exportWidth.value, exportHeight.value)
                onClicked: savePicker.open()
            }
        }

        Connections {
            target: pane.generation
            function onImageSaved() { exportDialog.close() }
        }

        DesktopFilePicker {
            id: savePicker
            title: qsTr("Save generated image")
            save: true
            defaultSuffix: formats.currentIndex >= 0 ? formats.currentValue : ""
            nameFilters: [qsTr("%1 image (*.%2)").arg(formats.currentText).arg(defaultSuffix)]
            onAccepted: {
                if (!exportDialog.visible)
                    return
                pane.generation.exportImage(selectedFile, defaultSuffix, exportWidth.value, exportHeight.value,
                                            formats.supportsQuality ? quality.value : -1)
            }
        }
    }
}
