#!/usr/bin/env node
// Acceptance check for the folder tools/build-web-module.sh writes. It checks
// the notices and core.json, asks the module who it is, offers it malformed
// containers, times every fixture's frames and runs LibFuturo's `fp run` over
// them against tests/libfuturo_web/expected.json.
//
//   node tools/check-web-module.mjs OUTPUT_DIR [--libfuturo DIR] [--require-pinned]
//
// --require-pinned refuses a build that took LibFuturo from LIBFUTURO_SOURCE.
// Node built-ins only. `fp run` and its input parser come from the LibFuturo
// tree the module was built with, OUTPUT_DIR/source/libfuturo by default.
import { spawnSync } from "node:child_process";
import { createHash } from "node:crypto";
import { mkdirSync, readdirSync, readFileSync, statSync, writeFileSync } from "node:fs";
import { join, resolve } from "node:path";
import { fileURLToPath, pathToFileURL } from "node:url";
import { parseArgs } from "node:util";

const MODULE = "libfuturo-astrocade";
const NOTICES = [
  "ballercade/LICENSE", "ballercade/THIRD-PARTY-NOTICES.md",
  "libfuturo/LICENSE", "libfuturo/NOTICE-palette.md",
  "emscripten/LICENSE", "emscripten/AUTHORS", "musl/COPYRIGHT",
  "compiler-rt/LICENSE.TXT", "compiler-rt/CREDITS.TXT",
];
const FIRMWARE_BYTES = 8192;
const HEADER_BYTES = 16;
const CART_SIZES = [2048, 4096, 8192];
const RUNS = 3;
// One fp run takes seconds. Past this the module is taken to be hung.
const FP_RUN_TIMEOUT_MS = 60_000;
// lf_status values of the pinned public header.
const OK = 0;
const INVALID = 1;
const UNSUPPORTED = 2;
const LIMIT = 3;

const fixtureSources = fileURLToPath(new URL("../tests/libfuturo_web/", import.meta.url));
const sha256 = bytes => createHash("sha256").update(bytes).digest("hex");

function check(condition, message) {
  if (!condition) throw new Error(message);
}

function same(actual, expected, what) {
  check(actual === expected, `${what} is ${actual}, expected ${expected}`);
}

function nonEmpty(path) {
  try {
    return statSync(path).size > 0;
  } catch {
    return false;
  }
}

function checkPackage(out, names, requirePinned) {
  const files = [
    `${MODULE}.mjs`, `${MODULE}.wasm`, "core.json", "build-info.txt",
    ...NOTICES.map(name => `licenses/${name}`),
    ...names.map(name => `fixtures/${name}.bcpk`),
  ];
  for (const file of files) check(nonEmpty(join(out, file)), `${file} is missing or empty`);
  same(readdirSync(join(out, "fixtures")).sort().join(" "),
    names.map(name => `${name}.bcpk`).sort().join(" "), "the fixtures folder");

  const info = Object.fromEntries(readFileSync(join(out, "build-info.txt"), "utf8")
    .trim().split("\n").map(line => [line.split("=")[0], line.slice(line.indexOf("=") + 1)]));
  check(info.libfuturo_revision && info.emsdk_image, "build-info.txt names no revision or image");
  check(!requirePinned || info.libfuturo_pinned === "yes",
    `this is not the pinned build: LibFuturo ${info.libfuturo_revision}`);
  if (info.libfuturo_pinned === "yes") {
    // The notices record the pins, so a moved pin has to move them too.
    const notices = readFileSync(join(out, "licenses/ballercade/THIRD-PARTY-NOTICES.md"), "utf8");
    for (const pin of [info.libfuturo_revision, info.emsdk_image]) {
      check(notices.includes(pin), `THIRD-PARTY-NOTICES.md does not record ${pin}`);
    }
  }

  const identity = JSON.parse(readFileSync(join(out, "core.json"), "utf8"));
  for (const field of ["core", "version", "buildId"]) {
    check(typeof identity[field] === "string" && identity[field], `core.json has no ${field}`);
  }
  check(/^[0-9a-f]{40}(-dirty)?$/.test(identity.sourceRevision), "core.json has no source revision");
  for (const field of ["apiRevision", "abiRevision", "behaviorRevision"]) {
    same(identity[field], 1, `core.json ${field}`);
  }
  for (const field of ["profiles", "configurations"]) {
    check(Array.isArray(identity[field]) && identity[field].length === 1 && identity[field][0],
      `core.json ${field} must name exactly one entry`);
  }
  console.log(`package: ${NOTICES.length} licence files, core.json and ${names.length} fixtures present; `
    + `LibFuturo ${info.libfuturo_revision}${info.libfuturo_pinned === "yes" ? " (pinned)" : " (NOT the pin)"}`);
  return identity;
}

async function openModule(out) {
  const { default: create } = await import(pathToFileURL(join(out, `${MODULE}.mjs`)).href);
  return create();
}

// lfweb_create with two ids, which the module reads from its own memory.
function createSession(module, profile, configuration) {
  const pointers = [profile, configuration].map(text => {
    const size = module.lengthBytesUTF8(text) + 1;
    const pointer = module._malloc(size);
    module.stringToUTF8(text, pointer, size);
    return pointer;
  });
  const status = module._lfweb_create(...pointers);
  pointers.forEach(pointer => module._free(pointer));
  return status;
}

function loadContent(module, bytes) {
  const pointer = module._malloc(bytes.length);
  module.HEAPU8.set(bytes, pointer);
  const status = module._lfweb_load(pointer, bytes.length);
  module._free(pointer);
  return status;
}

function checkIdentity(module, identity) {
  const [profile] = identity.profiles;
  const [configuration] = identity.configurations;
  same(createSession(module, `${profile}-unknown`, configuration), INVALID, "an unknown profile");
  same(createSession(module, profile, `${configuration}-unknown`), UNSUPPORTED, "an unknown configuration");
  same(createSession(module, profile, configuration), OK, "the core.json profile and configuration");

  const text = name => module.UTF8ToString(module[name]());
  same(text("_lfweb_core_id"), identity.core, "the module's core id");
  same(text("_lfweb_core_version"), identity.version, "the module's version");
  same(text("_lfweb_build_id"), identity.buildId, "the module's build ID");
  same(text("_lfweb_profile_id"), profile, "the module's profile id");
  same(text("_lfweb_configuration_id"), configuration, "the module's configuration id");
  same(module._lfweb_api_revision(), identity.apiRevision, "the module's API revision");
  same(module._lfweb_behavior_revision(), identity.behaviorRevision, "the module's behaviour revision");
  same(`${module._lfweb_width()}x${module._lfweb_height()}`, "160x102", "the picture size");
  same(`${module._lfweb_fps_num()}/${module._lfweb_fps_den()}`, "14318181/238420", "the frame rate");
  same(`${module._lfweb_par_num()}/${module._lfweb_par_den()}`, "1/1", "the pixel aspect");
  same(module._lfweb_audio_rate(), 48000, "the audio rate");
  console.log(`identity: ${identity.core} ${identity.version} ${identity.buildId}, ${profile}, `
    + `${configuration}, 160x102, 14318181/238420 frames/s, pixel aspect 1/1, 48000 Hz`);
}

function container(firmwareBytes, cartBytes, { magic = "BCPK", version = 1 } = {}) {
  const bytes = Buffer.alloc(HEADER_BYTES + firmwareBytes + cartBytes);
  bytes.write(magic, 0, "latin1");
  bytes.writeUInt32LE(version, 4);
  bytes.writeUInt32LE(firmwareBytes, 8);
  bytes.writeUInt32LE(cartBytes, 12);
  return bytes;
}

// Expects a created session. The fixtures supply the accepted cartridge sizes.
function checkRefusals(module, fixtures) {
  const largest = container(FIRMWARE_BYTES, 8192);
  const middle = container(FIRMWARE_BYTES, 4096);
  const refused = [
    ["one byte over the largest container", Buffer.concat([largest, Buffer.alloc(1)]), LIMIT],
    ["shorter than the header", largest.subarray(0, HEADER_BYTES - 1), INVALID],
    ["wrong magic", container(FIRMWARE_BYTES, 4096, { magic: "BCPX" }), INVALID],
    ["version 2", container(FIRMWARE_BYTES, 4096, { version: 2 }), UNSUPPORTED],
    ["4 KiB of firmware", container(4096, 4096), UNSUPPORTED],
    ["a 3 KiB cartridge", container(FIRMWARE_BYTES, 3072), UNSUPPORTED],
    ["one byte short", middle.subarray(0, middle.length - 1), INVALID],
    ["one byte long", Buffer.concat([middle, Buffer.alloc(1)]), INVALID],
  ];
  for (const [what, bytes, status] of refused) {
    same(loadContent(module, bytes), status, `the status for content ${what}`);
  }
  const sizes = new Set();
  for (const [name, bytes] of fixtures) {
    same(loadContent(module, bytes), OK, `${name}: the load status`);
    sizes.add(bytes.readUInt32LE(12));
  }
  same([...sizes].sort((a, b) => a - b).join(" "), CART_SIZES.join(" "), "the loaded cartridge sizes");
  console.log(`refusals: ${refused.length} malformed containers refused with the documented status; `
    + "2, 4 and 8 KiB cartridges load");
}

// Times one host frame: the advance call, including the bridge's RGBA pass.
function timeFrames(module, identity, name, content, held) {
  same(createSession(module, identity.profiles[0], identity.configurations[0]), OK, `${name}: create`);
  same(loadContent(module, content), OK, `${name}: load`);
  let total = 0;
  let worst = 0;
  held.forEach((buttons, frame) => {
    const start = performance.now();
    const samples = module._lfweb_advance(buttons);
    const spent = performance.now() - start;
    check(samples > 0, `${name}: advance failed at frame ${frame}`);
    total += spent;
    worst = Math.max(worst, spent);
  });
  return { mean: total / held.length, max: worst };
}

function fpRun(libfuturo, out, name, fixture, expect) {
  const input = fixture.input === null ? [] : ["--input", join(fixtureSources, fixture.input)];
  const run = spawnSync(process.execPath, [
    join(libfuturo, "scripts/fp"), "run",
    "--module", join(out, `${MODULE}.mjs`),
    "--content", join(out, "fixtures", `${name}.bcpk`),
    "--frames", String(fixture.frames), ...input,
    "--repeat", String(RUNS), "--audio-rate", "48000", "--expect", expect,
  ], { encoding: "utf8", timeout: FP_RUN_TIMEOUT_MS, killSignal: "SIGKILL" });
  if (run.error) throw new Error(`${name}: fp run did not finish: ${run.error.message}`);
  let report;
  try {
    report = JSON.parse(run.stdout);
  } catch {
    throw new Error(`${name}: fp run printed no report (exit ${run.status}): ${run.stderr.trim()}`);
  }
  return { status: run.status, report };
}

async function main() {
  const { values, positionals } = parseArgs({
    allowPositionals: true,
    options: { libfuturo: { type: "string" }, "require-pinned": { type: "boolean" } },
  });
  if (positionals.length !== 1) {
    console.error("Usage: node tools/check-web-module.mjs OUTPUT_DIR [--libfuturo DIR] [--require-pinned]");
    return 2;
  }
  const out = resolve(positionals[0]);
  const libfuturo = resolve(values.libfuturo ?? join(out, "source/libfuturo"));
  const { fixtures } = JSON.parse(readFileSync(join(fixtureSources, "expected.json"), "utf8"));
  const names = Object.keys(fixtures);
  check(names.length > 0, "expected.json lists no fixtures");

  const identity = checkPackage(out, names, values["require-pinned"]);
  const module = await openModule(out);
  checkIdentity(module, identity);
  const contents = new Map(names.map(name =>
    [name, readFileSync(join(out, "fixtures", `${name}.bcpk`))]));
  checkRefusals(module, contents);

  const { parseScript } = await import(pathToFileURL(join(libfuturo, "scripts/fp-run.mjs")).href);
  const expectDirectory = join(out, "expect");
  mkdirSync(expectDirectory, { recursive: true });
  for (const name of names) {
    const fixture = fixtures[name];
    const content = contents.get(name);
    // The native route packs the same bytes, or the hashes below mean nothing.
    same(sha256(content), fixture.content.sha256, `${name}: the content SHA-256`);
    const held = fixture.input === null
      ? new Uint32Array(fixture.frames)
      : parseScript(readFileSync(join(fixtureSources, fixture.input), "utf8"), {}, fixture.frames);

    // fp run goes first: it has a timeout, and the timing pass below runs in
    // this process, where a hung module would end only at the job's timeout.
    const expect = join(expectDirectory, `${name}.json`);
    const { content: wantContent, video, audio } = fixture;
    writeFileSync(expect, `${JSON.stringify({ content: wantContent, video, audio }, null, 2)}\n`);
    const { status, report } = fpRun(libfuturo, out, name, fixture, expect);
    writeFileSync(join(expectDirectory, `${name}.report.json`), `${JSON.stringify(report, null, 2)}\n`);
    const mismatches = report.expect?.mismatches.map(entry => entry.field).join(", ");
    check(status === 0 && report.result === "pass", `${name}: fp run ${report.result} (exit ${status})`
      + `${mismatches ? `, mismatched ${mismatches}` : ""}${report.error ? `, ${report.error}` : ""}`);
    same(report.determinism.status, "pass", `${name}: determinism`);
    same(report.determinism.runs, RUNS, `${name}: the number of runs`);
    same(report.expect.compared, 2, `${name}: the number of compared hashes`);
    const time = timeFrames(module, identity, name, content, held);
    console.log(`${name}: ${fixture.frames} frames, mean ${time.mean.toFixed(2)} ms and `
      + `max ${time.max.toFixed(2)} ms per frame; fp run pass, ${RUNS} runs, `
      + `${report.audio.silent ? "silent" : "audible"}, battery ${report.battery.status}, `
      + `state ${report.state.status}`);
  }

  // A comparison that cannot fail proves nothing: one changed hash must exit 1.
  const [control] = names;
  const altered = JSON.parse(readFileSync(join(expectDirectory, `${control}.json`), "utf8"));
  altered.video.hash = (altered.video.hash[0] === "0" ? "1" : "0") + altered.video.hash.slice(1);
  const alteredPath = join(expectDirectory, "negative-control.json");
  writeFileSync(alteredPath, `${JSON.stringify(altered, null, 2)}\n`);
  const { status, report } = fpRun(libfuturo, out, control, fixtures[control], alteredPath);
  same(status, 1, `negative control: the exit status of fp run with a changed ${control} hash`);
  same(report.expect?.mismatches.map(entry => entry.field).join(" "), "video.hash",
    "negative control: the mismatched field");
  console.log(`negative control: a changed ${control} video hash made fp run exit 1`);
  console.log(`web module check passed; module SHA-256 wasm ${sha256(readFileSync(join(out, `${MODULE}.wasm`)))}, `
    + `mjs ${sha256(readFileSync(join(out, `${MODULE}.mjs`)))}`);
  return 0;
}

try {
  process.exitCode = await main();
} catch (error) {
  console.error(`check-web-module: ${error.message}`);
  process.exitCode = 1;
}
