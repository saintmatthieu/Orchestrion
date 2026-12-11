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

// Orchestrion's context menu: a popup-coloured slip edged with metal, as the
// tooltips are, that fades in and out. Its items are OrchestrionMenuItem and
// OrchestrionMenuSeparator (a plain MenuItem has the platform style).
Menu {
    id: root

    readonly property int fadeDuration: 120

    padding: 4
    margins: 8

    enter: Transition {
        NumberAnimation {
            property: "opacity"
            from: 0
            to: 1
            duration: root.fadeDuration
            easing.type: Easing.OutQuad
        }
    }
    exit: Transition {
        NumberAnimation {
            property: "opacity"
            from: 1
            to: 0
            duration: root.fadeDuration
            easing.type: Easing.InQuad
        }
    }

    background: Rectangle {
        implicitWidth: 200
        color: Theme.popup
        border.color: Theme.metal
        border.width: 1
        radius: 6
    }
}
