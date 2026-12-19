pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Pane {
    id: pane

    required property ImageGenerationModel generation
    required property real uiScale
    required property bool enterToRun
    signal openModelsRequested
    readonly property var availableModels: generation.models.filter(row => !row.error)
    readonly property string unavailableModels: generation.models.filter(row => row.error)
        .map(row => qsTr("%1 — %2").arg(row.label).arg(row.error)).join("\n")

    padding: 8 * uiScale
    onVisibleChanged: if (visible) generation.refresh()
    Component.onCompleted: if (visible) generation.refresh()

    function run(): void {
        if (submit.enabled && !generation.running)
            generation.start(models.currentValue, prompt.text, widthInput.value, heightInput.value,
                             device.currentText)
    }

    contentItem: ScrollView {
        id: viewport
        contentWidth: availableWidth
        ScrollBar.horizontal.policy: ScrollBar.AlwaysOff

        ColumnLayout {
            width: viewport.availableWidth
            height: Math.max(implicitHeight, viewport.availableHeight)
            spacing: 8 * pane.uiScale

            RowLayout {
                Layout.fillWidth: true
                Label {
                    text: qsTr("Image generation")
                    Layout.fillWidth: true
                    elide: Text.ElideRight
                    font.bold: true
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

            RowLayout {
                Layout.fillWidth: true
                visible: pane.generation.complete
                Label {
                    Layout.fillWidth: true
                    text: qsTr("%1 × %2 pixels").arg(pane.generation.sourceSize.width)
                                                    .arg(pane.generation.sourceSize.height)
                }
                Button {
                    text: qsTr("Export…")
                    enabled: !pane.generation.exporting && !pane.generation.unloading && formats.count > 0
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
                        enabled: !pane.generation.running && !pane.generation.exporting && !pane.generation.unloading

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
                            property string selectedKey: ""
                            readonly property var row: currentIndex < 0 ? null : pane.availableModels[currentIndex]
                            onActivated: selectedKey = currentValue
                            onRowChanged: {
                                if (row) {
                                    widthInput.value = row.width
                                    heightInput.value = row.height
                                }
                            }
                        }

                        Label { text: qsTr("Device") }
                        ComboBox {
                            id: device
                            Layout.fillWidth: true
                            Layout.minimumWidth: 0
                            model: models.row?.devices ?? []
                            currentIndex: model.length ? Math.max(0, model.indexOf(models.row.device)) : -1
                            Accessible.name: qsTr("Generation device")
                        }

                        Label { text: qsTr("Width") }
                        SpinBox {
                            id: widthInput
                            Layout.fillWidth: true
                            from: models.row?.minimum ?? 256
                            to: models.row?.maximum ?? 1024
                            stepSize: models.row?.step ?? 8
                            editable: true
                            Accessible.name: qsTr("Generation width in pixels")
                        }
                        Label { text: qsTr("Height") }
                        SpinBox {
                            id: heightInput
                            Layout.fillWidth: true
                            from: widthInput.from
                            to: widthInput.to
                            stepSize: widthInput.stepSize
                            editable: true
                            Accessible.name: qsTr("Generation height in pixels")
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
                            readOnly: pane.generation.running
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
                        Label {
                            Layout.fillWidth: true
                            visible: models.row !== null && !pane.generation.running
                            text: qsTr("Dimensions must be multiples of %1.").arg(widthInput.stepSize)
                            wrapMode: Text.Wrap
                        }
                        Button {
                            text: qsTr("Unload model")
                            enabled: !pane.generation.running && !pane.generation.exporting && !pane.generation.unloading
                            onClicked: pane.generation.unload()
                        }
                        ToolButton {
                            id: submit
                            objectName: "runImageGeneration"
                            text: pane.generation.running
                                ? (pane.generation.stopping ? qsTr("Stopping…") : qsTr("Cancel"))
                                : qsTr("Run")
                            icon.source: pane.generation.running ? "icons/stop.svg" : "icons/send.svg"
                            icon.width: 20 * pane.uiScale
                            icon.height: 20 * pane.uiScale
                            Accessible.name: text
                            enabled: !pane.generation.exporting && !pane.generation.unloading && (pane.generation.running ? !pane.generation.stopping :
                                models.row !== null && prompt.text.trim().length > 0 &&
                                widthInput.value % widthInput.stepSize === 0 && heightInput.value % heightInput.stepSize === 0)
                            onClicked: pane.generation.running ? pane.generation.cancel() : pane.run()
                        }
                    }
                }
            }
        }
    }

    Dialog {
        id: exportDialog
        title: qsTr("Export image")
        modal: true
        anchors.centerIn: parent
        width: Math.min(pane.width, 420 * pane.uiScale)
        padding: 12 * pane.uiScale
        readonly property real ratio: pane.generation.sourceSize.width / Math.max(1, pane.generation.sourceSize.height)

        onAboutToShow: {
            locked.checked = true
            exportWidth.value = pane.generation.sourceSize.width
            exportHeight.value = pane.generation.sourceSize.height
            formats.currentIndex = 0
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
                    Accessible.name: qsTr("Export width in pixels")
                    onValueModified: if (locked.checked) {
                        exportHeight.value = Math.max(1, Math.round(value / exportDialog.ratio))
                        if (exportHeight.value === exportHeight.to)
                            value = Math.max(1, Math.round(exportHeight.value * exportDialog.ratio))
                    }
                }
                Label { text: qsTr("Height (pixels)") }
                SpinBox {
                    id: exportHeight
                    Layout.fillWidth: true
                    from: 1
                    to: pane.generation.exportSideLimit
                    editable: true
                    Accessible.name: qsTr("Export height in pixels")
                    onValueModified: if (locked.checked) {
                        exportWidth.value = Math.max(1, Math.round(value * exportDialog.ratio))
                        if (exportWidth.value === exportWidth.to)
                            value = Math.max(1, Math.round(exportWidth.value / exportDialog.ratio))
                    }
                }
                Label { text: qsTr("Format") }
                ComboBox {
                    id: formats
                    Layout.fillWidth: true
                    model: pane.generation.formats
                    textRole: "label"
                    valueRole: "key"
                    Accessible.name: qsTr("Export format")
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
                    Accessible.name: qsTr("Export quality")
                }
            }
            CheckBox {
                id: locked
                text: qsTr("Lock aspect ratio")
                onToggled: if (checked) {
                    exportHeight.value = Math.max(1, Math.round(exportWidth.value / exportDialog.ratio))
                    if (exportHeight.value === exportHeight.to)
                        exportWidth.value = Math.max(1, Math.round(exportHeight.value * exportDialog.ratio))
                }
            }
            Label {
                Layout.fillWidth: true
                visible: !pane.generation.validExportSize(exportWidth.value, exportHeight.value)
                text: qsTr("Reduce the export dimensions to at most 32 megapixels.")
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
                enabled: formats.currentIndex >= 0 && pane.generation.complete &&
                    pane.generation.validExportSize(exportWidth.value, exportHeight.value)
                onClicked: savePicker.open()
            }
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
                if (pane.generation.exporting)
                    exportDialog.close()
            }
        }
    }
}
