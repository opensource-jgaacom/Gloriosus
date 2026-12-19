pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Dialogs

QtObject {
    id: picker

    property string title
    property list<string> nameFilters
    property bool save: false
    property string defaultSuffix
    property bool confirmOverwrite: true
    property url selectedFile
    signal accepted()

    function open() {
        if (Qt.platform.os === "linux") {
            const suggestedName = save && defaultSuffix ? qsTr("export") + "." + defaultSuffix : ""
            portal.open(title, nameFilters, save, suggestedName)
        } else {
            if (!platformDialog)
                platformDialog = platformDialogComponent.createObject(picker)
            platformDialog.open()
        }
    }

    function acceptFile(file: url) {
        selectedFile = file
        accepted()
    }

    property PortalFilePicker portal: PortalFilePicker {
        onAccepted: file => picker.acceptFile(file)
    }

    property FileDialog platformDialog
    property Component platformDialogComponent: Component {
        FileDialog {
            title: picker.title
            nameFilters: picker.nameFilters
            fileMode: picker.save ? FileDialog.SaveFile : FileDialog.OpenFile
            defaultSuffix: picker.defaultSuffix
            options: picker.confirmOverwrite ? 0 : FileDialog.DontConfirmOverwrite
            onAccepted: picker.acceptFile(selectedFile)
        }
    }
}
