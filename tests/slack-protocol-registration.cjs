const assert = require("node:assert/strict");
const fs = require("node:fs");
const os = require("node:os");
const path = require("node:path");
const vm = require("node:vm");
const { spawnSync } = require("node:child_process");
assert.equal(process.argv.length, 5, "Usage: slack-protocol-registration.cjs ASAR_MODULE ARCHIVE PATCH_HELPER");
const patcher = require(path.resolve(process.argv[4]));
const asar = require(process.argv[2]);
const source = asar.extractFile(process.argv[3], patcher.bundlePath).toString("utf8");
// Locate the vendor conditional by its unchanged condition, logger and WebDriver
// branch. The same regression must fail against the original vendor bundle.
const startPattern = /!\(0,(?<gate>[\w$]+)\.(?<gateMember>[\w$]+)\)\(\)&&!(?<options>[\w$]+)\.isDevMode\?/g;
const starts = [...source.matchAll(startPattern)].filter((match) =>
	source.slice(match.index, match.index + 650).includes('"Failed to install protocol handler for slack:// links"'));
assert.equal(starts.length, 1, "Expected one Slack registration conditional");
const start = starts[0];
const tail = source.slice(start.index);
const end = tail.indexOf('["--test-type=webdriver"])');
assert(end > 0, "Expected unchanged WebDriver registration branch");
const conditional = tail.slice(0, end + '["--test-type=webdriver"])'.length);
const electron = conditional.match(/(?<name>[\w$]+)\.app\.setAsDefaultProtocolClient\("slack"/)?.groups.name;
const logger = conditional.match(/(?<name>[\w$]+)\.(?<member>[\w$]+)\.warn\("Failed to install protocol handler/)?.groups;
assert(electron && logger);

function register({ platform = "linux", registered = false, isDevMode = false,
	chromeDriver = false, excluded = false, setter = () => true } = {}) {
	const checks = [], writes = [], warnings = [];
	vm.runInNewContext(conditional, {
		process: { platform, execPath: "/vendor/slack" },
		[start.groups.gate]: { [start.groups.gateMember]: () => excluded },
		[start.groups.options]: { isDevMode, chromeDriver },
		[electron]: { app: {
			isDefaultProtocolClient(scheme) { checks.push(scheme); return registered; },
			setAsDefaultProtocolClient(...args) {
				writes.push(JSON.parse(JSON.stringify(args)));
				return setter(...args);
			}
		} },
		[logger.name]: { [logger.member]: { warn: (message) => warnings.push(message) } }
	});
	return { checks, writes, warnings };
}

async function main() {
	const temporary = fs.mkdtempSync(path.join(os.tmpdir(), "slack-registration-test-"));
	try {
		const managed = path.join(temporary, "managed-mimeapps.list");
		const link = path.join(temporary, "mimeapps.list");
		const contents = "[Default Applications]\nx-scheme-handler/slack=slack.desktop\n";
		fs.writeFileSync(managed, contents, { mode: 0o444 });
		fs.symlinkSync(managed, link);
		const inode = fs.lstatSync(link).ino;
		const setter = (scheme) => {
			assert.equal(scheme, "slack");
			const child = spawnSync(process.execPath, ["-e", `
				const fs = require("node:fs");
				fs.writeFileSync(process.argv[1] + ".new", process.argv[2]);
				fs.renameSync(process.argv[1] + ".new", process.argv[1]);
			`, link, contents], { encoding: "utf8" });
			assert.equal(child.status, 0, child.stderr);
			return true;
		};
		for (let attempt = 0; attempt < 2; attempt++) {
			const result = register({ registered: true, setter });
			assert.deepEqual(result, { checks: ["slack"], writes: [], warnings: [] });
			assert.equal(fs.lstatSync(link).ino, inode);
			assert.equal(fs.readlinkSync(link), managed);
		}
		assert.deepEqual(register({ setter }), { checks: ["slack"], writes: [["slack"]], warnings: [] });
		assert.equal(fs.lstatSync(link).isSymbolicLink(), false);
		assert.equal(fs.readFileSync(managed, "utf8"), contents);
		assert.equal(fs.readFileSync(link, "utf8"), contents);
		for (const platform of ["win32", "darwin"]) {
			assert.deepEqual(register({ platform, registered: true }),
				{ checks: [], writes: [["slack"]], warnings: [] });
		}
		for (const platform of ["linux", "win32", "darwin"]) {
			assert.deepEqual(register({ platform, isDevMode: true, chromeDriver: false, registered: true }),
				{ checks: [], writes: [], warnings: [] });
			assert.deepEqual(register({ platform, isDevMode: true, chromeDriver: true, registered: true }),
				{ checks: [], writes: [["slack", "/vendor/slack", ["--test-type=webdriver"]]], warnings: [] });
		}
		assert.deepEqual(register({ excluded: true }), { checks: [], writes: [], warnings: [] });
		assert.equal(register({ setter: () => false }).warnings.length, 1);
		const failure = new Error("registration failed");
		assert.throws(() => register({ setter: () => { throw failure; } }), (error) => error === failure);

		// Exercise archive preservation with literal glob characters, native/helper
		// unpacked files, an executable, and a symlink. The main source is the real
		// vendor conditional with only the tested guard removed for this fixture.
		const fixture = path.join(temporary, "fixture");
		fs.mkdirSync(path.join(fixture, "dist"), { recursive: true });
		const original = source.replace(/\(process\.platform==="linux"&&[\w$]+\.app\.isDefaultProtocolClient\("slack"\)\|\|([\w$]+\.app\.setAsDefaultProtocolClient\("slack"\))\)/, "$1");
		assert.notEqual(original, source);
		assert.throws(() => patcher.patchSource(source), /review vendor update/);
		assert.throws(() => patcher.patchSource(original + original), /review vendor update/);
		assert.throws(() => patcher.patchSource(original.replace('"--test-type=webdriver"', '"--vendor-changed"')), /review vendor update/);
		fs.writeFileSync(path.join(fixture, patcher.bundlePath), original);
		const names = ["helper[one].js", "native{one}.node", "star*.node", "question?.js", "at@name+test.js", "comma,name.js"];
		for (const name of names) fs.writeFileSync(path.join(fixture, name), `preserve ${name}`);
		fs.chmodSync(path.join(fixture, names[0]), 0o755);
		fs.symlinkSync(names[0], path.join(fixture, "helper-link"));
		const archive = path.join(temporary, "fixture.asar");
		const unpack = `{${names.map((name) => patcher.literalGlob(path.join(fixture, name))).join(",")}}`;
		await asar.createPackageWithOptions(fixture, archive, { unpack });
		const unpacked = names.map((name) => path.join(`${archive}.unpacked`, name));
		const before = unpacked.map((file) => ({ file, inode: fs.statSync(file).ino, mode: fs.statSync(file).mode, data: fs.readFileSync(file) }));
		const result = await patcher.patchArchive(asar, archive);
		assert.equal(result.unpackedFiles, names.length);
		assert.equal(asar.extractFile(archive, patcher.bundlePath).toString("utf8"), source);
		for (const item of before) {
			assert.equal(fs.statSync(item.file).ino, item.inode);
			assert.equal(fs.statSync(item.file).mode, item.mode);
			assert(fs.readFileSync(item.file).equals(item.data));
		}
	} finally {
		fs.rmSync(temporary, { recursive: true, force: true });
	}
	console.log("Slack registration preserves Linux MIME links, other platforms, WebDriver behavior and unpacked archive files.");
}

main().catch((error) => { console.error(error); process.exitCode = 1; });
