const assert = require("node:assert/strict");
const fs = require("node:fs");
const os = require("node:os");
const path = require("node:path");
const vm = require("node:vm");
const { spawnSync } = require("node:child_process");


const candidates = process.argv.slice(2).map(name => fs.readFileSync(name, "utf8"))
	.filter(source => source.includes(".setAsDefaultProtocolClient("));
assert.equal(candidates.length, 1, "Expected exactly one protocol registration bundle");
const source = candidates[0];
// Find the vendor registration routine by its role, not the inserted guard.
const routines = [...source.matchAll(/registerProtocolClient:(?<routine>function\(\)\{if\("win32"===process.platform\)return;let (?<scheme>[\w$]+)=(?<resolve>[\w$]+)\((?<app>[\w$]+)\.isPackaged\);try\{[\s\S]*?)\},startHandlingNativeUrls:/g)];
assert.equal(routines.length, 1, "Expected exactly one protocol registration routine");
const routine = routines[0].groups.routine + "}";
const logger = routine.match(/(?<name>[\w$]+)\.warning\("Failed to register protocol handler"/)?.groups.name;
assert(logger, "Registration failure logger must remain identifiable");

function register({ platform = "linux", packaged = true, registered = false, setter = () => true } = {}) {
	const checks = [];
	const writes = [];
	const resolutions = [];
	const warnings = [];
	const app = {
		isPackaged: packaged,
		isDefaultProtocolClient(scheme) {
			checks.push(scheme);
			return registered;
		},
		setAsDefaultProtocolClient(scheme) {
			writes.push(scheme);
			return setter(scheme);
		}
	};
	const call = vm.runInNewContext(`(${routine})`, {
		process: { platform },
		[routines[0].groups.app]: app,
		[routines[0].groups.resolve]: (isPackaged) => {
			resolutions.push(isPackaged);
			return isPackaged ? "codex" : "codex-dev";
		},
		[logger]: { warning: (message, details) => warnings.push({ message, details }) }
	});
	call();
	return { checks, writes, resolutions, warnings };
}

const temporary = fs.mkdtempSync(path.join(os.tmpdir(), "chatgpt-protocol-registration-"));
try {
	const managed = path.join(temporary, "managed-mimeapps.list");
	const link = path.join(temporary, "mimeapps.list");
	const contents = "[Default Applications]\nx-scheme-handler/codex=chatgpt.desktop\n";
	fs.writeFileSync(managed, contents, { mode: 0o444 });
	fs.symlinkSync(managed, link);
	const originalInode = fs.lstatSync(link).ino;
	const replaceAssociation = (scheme) => {
		assert.equal(scheme, "codex");
		// Model the observed xdg-mime write/rename in a real child process.
		const child = spawnSync(process.execPath, ["-e", `
			const fs = require("node:fs");
			const target = process.argv[1];
			fs.writeFileSync(target + ".new", process.argv[2]);
			fs.renameSync(target + ".new", target);
		`, link, contents], { encoding: "utf8" });
		assert.equal(child.status, 0, child.stderr);
		return true;
	};
	for (let launch = 0; launch < 2; launch++) {
		const result = register({ registered: true, setter: replaceAssociation });
		assert.deepEqual(result.checks, ["codex"]);
		assert.deepEqual(result.writes, []);
		assert.deepEqual(result.warnings, []);
		assert.equal(fs.lstatSync(link).ino, originalInode);
		assert.equal(fs.readlinkSync(link), managed);
		assert.equal(fs.readFileSync(managed, "utf8"), contents);
	}

	// The guard must still allow first registration; this also proves the
	// setter fixture really would replace the symlink if invoked above.
	const firstRegistration = register({ setter: replaceAssociation });
	assert.deepEqual(firstRegistration.checks, ["codex"]);
	assert.deepEqual(firstRegistration.writes, ["codex"]);
	assert.equal(fs.lstatSync(link).isSymbolicLink(), false);
	assert.equal(fs.readFileSync(link, "utf8"), contents);
	assert.equal(fs.readFileSync(managed, "utf8"), contents);

	const development = register({ packaged: false });
	assert.deepEqual(development.resolutions, [false]);
	assert.deepEqual(development.checks, ["codex-dev"]);
	assert.deepEqual(development.writes, ["codex-dev"]);

	const failed = register({ setter: () => false });
	assert.equal(failed.warnings.length, 1);
	assert.equal(failed.warnings[0].message, "Failed to register protocol handler");
	assert.equal(failed.warnings[0].details.safe.scheme, "codex");
	assert.equal(failed.warnings[0].details.safe.isPackaged, true);

	const failure = new Error("registration failed");
	const thrown = register({ setter: () => { throw failure; } });
	assert.equal(thrown.warnings.length, 1);
	assert.equal(thrown.warnings[0].details.sensitive.error, failure);

	const windows = register({ platform: "win32" });
	assert.deepEqual(windows, { checks: [], writes: [], resolutions: [], warnings: [] });
	const mac = register({ platform: "darwin", registered: true });
	assert.deepEqual(mac.checks, []);
	assert.deepEqual(mac.writes, ["codex"]);
	assert.deepEqual(mac.warnings, []);
} finally {
	fs.rmSync(temporary, { recursive: true, force: true });
}

console.log("Protocol registration preserves existing Linux associations and other platforms' behavior.");
