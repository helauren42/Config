-- The colorscheme and UI chrome (borders, cursor line number, selection,
-- search) follow the desktop theme: ~/.config/themes/apply writes
-- lua/config/palette.lua, then calls DesktopThemeReload() in every running
-- nvim so they switch live. Code colours come from the colorscheme itself.
local function palette()
  package.loaded["config.palette"] = nil
  local ok, p = pcall(require, "config.palette")
  return ok and p or nil
end

local p = palette() or { colorscheme = "tokyonight" }

vim.api.nvim_create_autocmd("ColorScheme", {
  group = vim.api.nvim_create_augroup("desktop_theme", { clear = true }),
  callback = function()
    if not p.accent then
      return
    end
    local set = vim.api.nvim_set_hl
    set(0, "FloatBorder", { fg = p.accent })
    set(0, "FloatTitle", { fg = p.accent, bold = true })
    set(0, "WinSeparator", { fg = p.overlay })
    set(0, "CursorLineNr", { fg = p.accent, bold = true })
    set(0, "Visual", { bg = p.overlay })
    set(0, "Search", { fg = p.bg, bg = p.accent })
    set(0, "IncSearch", { fg = p.bg, bg = p.accent2 })
    set(0, "CurSearch", { fg = p.bg, bg = p.accent2 })
    set(0, "MatchParen", { fg = p.accent, bold = true })
  end,
})

-- Called remotely by ~/.config/themes/apply
function _G.DesktopThemeReload()
  p = palette() or p
  vim.cmd.colorscheme(p.colorscheme)
  return p.colorscheme
end

return {
  { "LazyVim/LazyVim", opts = { colorscheme = p.colorscheme } },
  {
    "folke/tokyonight.nvim",
    opts = {
      transparent = true,
      styles = {
        sidebars = "transparent",
        floats = "transparent",
      },
    },
  },
  {
    "ellisonleao/gruvbox.nvim",
    lazy = true,
    opts = { transparent_mode = true },
  },
}
