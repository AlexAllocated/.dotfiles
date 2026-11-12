// Avoid replacing a managed MIME file when Slack already owns its Linux URI.
const assert = require("node:assert/strict");
const fs = require("node:fs");
const os = require("node:os");
const path = require("node:path");

const bundlePath = "dist/main.bundle.cjs";
const registration = /(?<condition>!\(0,(?<gate>[\w$]+)\.(?<gateMember>[\w$]+)\)\(\)&&!(?<options>[\w$]+)\.isDevMode)\?(?<operation>(?<electron>[\w$]+)\.app\.setAsDefaultProtocolClient\("slack"\))\|\|(?<logger>[\w$]+)\.(?<loggerMember>[\w$]+)\.warn\("Failed to install protocol handler for slack:\/\/ links"\):(?<development>\k<options>\.isDevMode&&\k<options>\.chromeDriver&&\k<electron>\.app\.setAsDefaultProtocolClient\("slack",process\.execPath,\["--test-type=webdriver"\]\))/g;

function patchSource(source) {
	const matches = [...source.matchAll(registration)];
	assert.equal(matches.length, 1, "Expected one Slack production registration; review vendor update");
	assert.equal(source.split(".setAsDefaultProtocolClient(").length - 1, 2,
		"Expected production and WebDriver registration only; review vendor update");
	const match = matches[0];
	const start = match.index + match[0].indexOf(match.groups.operation);
	const operation = match.groups.operation;
	const guarded = `(process.platform==="linux"&&${match.groups.electron}.app.isDefaultProtocolClient("slack")||${operation})`;
	return source.slice(0, start) + guarded + source.slice(start + operation.length);
}

function entries(header, prefix = "") {
	return Object.entries(header.files).flatMap(([name, entry]) => {
		const relative = prefix + name;
		return entry.files ? entries(entry, relative + "/") : [[relative, entry]];
	});
}

function literalGlob(value) {
	return value.replace(/[\\*?\[\]{}()!+@,]/g, "\\$&");
}

function directoryFlags(header, prefix = "") {
	return Object.entries(header.files).flatMap(([name, entry]) => {
		if (!entry.files) return [];
		const relative = prefix + name;
		return [[relative, Boolean(entry.unpacked)], ...directoryFlags(entry, relative + "/")];
	});
}

async function patchArchive(asar, archive) {
	const originalHeader = asar.getRawHeader(archive).header;
	const original = entries(originalHeader);
	const main = original.find(([name]) => name === bundlePath)?.[1];
	assert(main && !main.unpacked && !main.link, "Expected packed Slack main bundle; review vendor update");
	const source = asar.extractFile(archive, bundlePath).toString("utf8");
	const patched = patchSource(source);
	const temporary = fs.mkdtempSync(path.join(os.tmpdir(), "slack-protocol-registration-"));
	try {
		const extracted = path.join(temporary, "source");
		const rebuilt = path.join(temporary, "app.asar");
		asar.extractAll(archive, extracted);
		fs.writeFileSync(path.join(extracted, bundlePath), patched);
		// ASAR matches unpack patterns against full source filenames. Escape every
		// name literally so native modules, JS helpers and assets retain their flags.
		const unpacked = original.filter(([, entry]) => entry.unpacked)
			.map(([name]) => literalGlob(path.join(extracted, name)));
		const unpack = unpacked.length > 1 ? `{${unpacked.join(",")}}` : unpacked[0];
		await asar.createPackageWithOptions(extracted, rebuilt, unpack ? { unpack } : {});
		const rebuiltHeader = asar.getRawHeader(rebuilt).header;
		const result = new Map(entries(rebuiltHeader));
		assert.deepEqual(directoryFlags(rebuiltHeader).sort(), directoryFlags(originalHeader).sort(),
			"Repacking changed directory unpack metadata; review vendor update");
		assert.deepEqual([...result.keys()].sort(), original.map(([name]) => name).sort(),
			"Repacking changed the Slack archive file roster");
		for (const [name, entry] of original) {
			const rebuiltEntry = result.get(name);
			assert.equal(Boolean(rebuiltEntry.unpacked), Boolean(entry.unpacked), `Unpacked state changed: ${name}`);
			assert.equal(Boolean(rebuiltEntry.executable), Boolean(entry.executable), `Executable state changed: ${name}`);
			assert.equal(rebuiltEntry.link, entry.link, `Archive link changed: ${name}`);
			if (entry.link || name === bundlePath) continue;
			assert(asar.extractFile(archive, name).equals(asar.extractFile(rebuilt, name)),
				`Repacking changed unrelated content: ${name}`);
		}
		assert.equal(asar.extractFile(rebuilt, bundlePath).toString("utf8"), patched);
		// Keep the original unpacked tree, including Nix's patched native binaries
		// and their filesystem modes. Only the packed main bundle has changed.
		fs.copyFileSync(rebuilt, archive);
		asar.uncache(archive);
		return { unpackedFiles: unpacked.length, files: original.length };
	} finally {
		fs.rmSync(temporary, { recursive: true, force: true });
	}
}

module.exports = { bundlePath, entries, literalGlob, patchSource, patchArchive };

if (require.main === module) {
	assert.equal(process.argv.length, 4, "Usage: patch-protocol-registration.cjs ASAR_MODULE ARCHIVE");
	patchArchive(require(process.argv[2]), process.argv[3]).then((result) => {
		console.log(`Slack protocol guard installed; preserved ${result.files} files and ${result.unpackedFiles} unpacked files.`);
	}).catch((error) => {
		console.error(error);
		process.exitCode = 1;
	});
}
