-- Relay's Hyprland integration. Add this line to
-- ~/.config/hypr/hyprland.lua, or require this file from it.
--
-- Opting in is what lets Appearance > Windows > Window Opacity control Relay
-- along with Omarchy's own windows: opaque when that setting is off, glassy
-- when it is on.
o.transparent_window({ class = "^relay$" })
