/*
 * This file is part of Orchestrion.
 *
 * Copyright (C) 2026 Matthieu Hodgkinson
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program. If not, see <https://www.gnu.org/licenses/>.
 */
import QtQuick 2.15
import QtQuick.Controls 2.15

import Orchestrion 1.0

// An item of an OrchestrionMenu: metal ink, filled with metal while
// highlighted (hovered or chosen with the keys), as the score shelf's
// toggles are when on; faint when disabled.
MenuItem {
    id: root

    implicitHeight: 30
    leftPadding: 12
    rightPadding: 12

    contentItem: Text {
        text: root.text
        color: !root.enabled ? Theme.inkFaint
             : root.highlighted ? Theme.backdrop : Theme.metalBright
        font.pixelSize: 14
        verticalAlignment: Text.AlignVCenter
        elide: Text.ElideRight
    }

    background: Rectangle {
        radius: 4
        color: root.highlighted && root.enabled ? Theme.metal : "transparent"
    }
}
