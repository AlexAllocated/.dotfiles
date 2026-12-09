-- Narrow compatibility recipes for the broken December 2026 upstream assets.
-- Older reviewed pins continue using their original registry recipes.
local pins = require("config.bootstrap").read_mason_lock()
local updating = vim.env.DOTFILES_NVIM_MASON_UPDATE == "1"
local modules = {}
for name, version in pairs({ jdtls = "v1.64.0", omnisharp = "v2.0.0" }) do
	if updating or pins[name] == version then
		table.insert(modules, "config.mason_fixes." .. name)
	end
end
return modules
