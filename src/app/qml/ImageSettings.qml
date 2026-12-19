pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

Item {
    id: page
    required property ImageGenerationModel generation
    required property real uiScale
    implicitHeight: fields.implicitHeight

    ColumnLayout {
        id: fields
        width: parent.width
        spacing: 10 * page.uiScale

        Label { text: qsTr("Default generation size") }
        ComboBox {
            Layout.fillWidth: true
            model: page.generation.sizes
            textRole: "label"
            valueRole: "key"
            currentIndex: Math.max(0, indexOfValue(page.generation.defaultSize))
            onActivated: page.generation.defaultSize = currentValue
            Accessible.name: qsTr("Default generation size")
        }

        Label { text: qsTr("Default sampling steps") }
        ImageStepsControl {
            steps: page.generation.defaultSteps
            maximumSteps: page.generation.maxSteps
            onStepsEdited: steps => page.generation.defaultSteps = steps
        }

        Label { text: qsTr("Default save format") }
        ComboBox {
            Layout.fillWidth: true
            model: page.generation.formats
            textRole: "label"
            valueRole: "key"
            currentIndex: indexOfValue(page.generation.defaultFormat)
            onActivated: page.generation.defaultFormat = currentValue
            Accessible.name: qsTr("Default save format")
        }

        Button {
            text: qsTr("Choose Save As formats…")
            enabled: page.generation.writableFormats.length > 0
            onClicked: {
                formatDialog.selection = page.generation.enabledFormats.slice()
                formatDialog.open()
            }
        }
        Label {
            visible: page.generation.writableFormats.length === 0
            text: qsTr("No writable image formats are available.")
        }
    }

    Dialog {
        id: formatDialog
        property var selection: []
        parent: page.Overlay.overlay
        anchors.centerIn: parent
        width: Math.min(440 * page.uiScale, (parent?.width ?? page.width) * 0.94)
        height: Math.min(520 * page.uiScale, (parent?.height ?? 520 * page.uiScale) * 0.94)
        padding: 8 * page.uiScale
        modal: true
        focus: true
        title: qsTr("Save As formats")
        standardButtons: Dialog.Ok | Dialog.Cancel
        onAccepted: page.generation.setEnabledFormats(selection)

        contentItem: ListView {
            clip: true
            model: page.generation.writableFormats
            ScrollBar.vertical: ScrollBar {}
            delegate: CheckBox {
                required property var modelData
                width: ListView.view?.width ?? implicitWidth
                text: modelData.label
                checked: formatDialog.selection.includes(modelData.key)
                enabled: !checked || formatDialog.selection.length > 1
                onToggled: {
                    if (checked)
                        formatDialog.selection = formatDialog.selection.concat([modelData.key])
                    else
                        formatDialog.selection = formatDialog.selection.filter(key => key !== modelData.key)
                }
            }
        }
    }
}
