-- The colorscheme follows the desktop theme: ~/.config/themes/apply writes
-- one colorscheme per theme into colors/ and the current one's name into
-- lua/config/palette.lua, then calls DesktopThemeReload() in every running
-- nvim so they switch live.
local function palette()
  package.loaded["config.palette"] = nil
  local ok, p = pcall(require, "config.palette")
  return ok and p or nil
end

local p = palette() or { colorscheme = "tokyonight" }

-- Called remotely by ~/.config/themes/apply
function _G.DesktopThemeReload()
  p = palette() or p
  vim.cmd.colorscheme(p.colorscheme)
  return p.colorscheme
end

return {
  { "LazyVim/LazyVim", opts = { colorscheme = p.colorscheme } },
}
