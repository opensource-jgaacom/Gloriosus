pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

RowLayout {
    id: control
    required property int steps
    required property int maximumSteps
    property int effectiveSteps: 0
    property bool fixedSteps: false
    signal stepsEdited(int steps)
    readonly property string stepsHint: qsTr("More steps take longer. The effect on quality depends on the model.")

    CheckBox {
        id: automatic
        text: qsTr("Auto")
        checked: control.steps === 0 || control.fixedSteps
        enabled: !control.fixedSteps
        onToggled: control.stepsEdited(checked ? 0 : Math.max(1, control.effectiveSteps))
        ToolTip.visible: hovered
        ToolTip.text: control.stepsHint
    }

    SpinBox {
        visible: !automatic.checked
        from: 1
        to: control.maximumSteps
        value: Math.max(1, control.steps)
        editable: true
        onValueModified: control.stepsEdited(value)
        Accessible.name: qsTr("Sampling steps")
        ToolTip.visible: hovered
        ToolTip.text: control.stepsHint
    }

    Label {
        visible: automatic.checked && control.effectiveSteps > 0
        text: control.fixedSteps ? qsTr("%1 fixed steps").arg(control.effectiveSteps)
                                 : qsTr("%1 steps").arg(control.effectiveSteps)
    }
}
