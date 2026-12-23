# Copyright Advanced Micro Devices, Inc.
# SPDX-License-Identifier: MIT

import json
from pathlib import Path

# dmgbuild supplies these paths. The artwork and Finder use the same coordinates.
app = Path(defines["app"])
layout = json.loads(Path(defines["layout"]).read_text(encoding="utf-8"))

format = "UDZO"
files = [str(app)]
symlinks = {"Applications": "/Applications"}
icon = str(app / "Contents" / "Resources" / "roc-optiq.icns")
background = defines["background"]
# Finder places the window from the bottom-left of the screen, and its height includes the
# title bar: 28 pt before macOS 26 and 32 pt on it, which trims 4 pt of plain margin.
title_bar_height = 28
window_rect = ((400, 360), (layout["width"], layout["height"] + title_bar_height))
icon_size = layout["iconSize"]
text_size = 13
icon_locations = {
    app.name: (layout["app"]["x"], layout["app"]["y"]),
    "Applications": (layout["applications"]["x"], layout["applications"]["y"]),
}
# Finder lists these when it shows hidden files. Park them below the tallest window a screen
# allows and inside the window width, so at most a vertical scroll bar appears.
hidden_y = 4000
hidden_columns = (layout["app"]["x"], layout["width"] // 2, layout["applications"]["x"])
for x, name in zip(hidden_columns, (".background.tiff", ".DS_Store", ".VolumeIcon.icns")):
    icon_locations[name] = (x, hidden_y)
