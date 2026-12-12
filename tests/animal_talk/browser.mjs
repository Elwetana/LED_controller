import assert from "node:assert/strict";
import {writeFile} from "node:fs/promises";
import {createRequire} from "node:module";
import {parseArgs} from "node:util";

const require = createRequire(import.meta.url);
const {chromium} = require(process.env.PLAYWRIGHT_MODULE || "playwright");
const {values: options} = parseArgs({options: {
    url: {type: "string", default: "http://127.0.0.1:8765"},
    output: {type: "string", default: "browser-results.json"},
    repeats: {type: "string", default: "100"},
    only: {type: "string", default: "all"},
    plan: {type: "string", default: "{}"},
    traffic: {type: "string", default: "0"},
    "offline-ms": {type: "string", default: "700"}
}});
const base = new URL(options.url);
const plan = JSON.parse(options.plan);
assert.ok(["all", "play", "network", "endurance", "traffic", "admin"].includes(options.only), "Unknown test group");
assert.ok(Number.isInteger(Number(options.repeats)) && Number(options.repeats) > 0, "Invalid repeat count");
assert.ok(Number.isInteger(Number(options.traffic)) && Number(options.traffic) >= 0, "Invalid traffic count");
assert.ok(Number.isInteger(Number(options["offline-ms"])) && Number(options["offline-ms"]) > 0, "Invalid offline duration");
assert.ok(options.only !== "traffic" || Number(options.traffic) > 0, "Set --traffic for the traffic group");
const results = {cases: [], performances: [], taps: [], console: [], enduranceRecoveries: []};
const sleep = ms => new Promise(resolve => setTimeout(resolve, ms));

async function until(description, check, timeout = 10000) {
    const deadline = Date.now() + timeout;
    do {
        const found = await check();
        if (found) return found;
        await sleep(20);
    } while (Date.now() < deadline);
    throw new Error("Timed out waiting for " + description);
}

async function snapshot() {
    const sent = Date.now();
    const response = await fetch(new URL("/__animal_talk_test__/snapshot", base), {signal: AbortSignal.timeout(2000)});
    const value = await response.json();
    return {...value, hostTime: (sent + Date.now()) / 2};
}

const phase = name => until(name, async () => {
    const state = await snapshot();
    return state.phase === name && state;
});

const settings = await (await fetch(new URL("/__animal_talk_test__/settings", base))).json();
assert.equal(settings.result, "ok", "Start the test-only server first");
results.settings = settings;
const framesPerMs = settings.rate * settings.speed / 1000;
const browser = await chromium.launch({executablePath: process.env.PLAYWRIGHT_CHROMIUM_EXECUTABLE || undefined});
let players = [];
let currentCase = "";

async function cleanup() {
    for (const {context, page, session} of players) {
        await context.setOffline(false);
        await page.unrouteAll({behavior: "wait"});
        // Cleanup can still release the token after a test deliberately loses the UI.
        await page.request.post(new URL("/animal_talk/leave", base).href, {data: session, timeout: 2000}).catch(() => {});
        await context.close();
    }
    players = [];
    await phase("lobby");
    const response = await fetch(new URL("/animal_talk/admin/reset", base), {method: "POST"});
    assert.equal((await response.json()).result, "ok");
}

async function join(count) {
    await cleanup();
    for (let i = 0; i < count; ++i) {
        const context = await browser.newContext();
        const page = await context.newPage();
        page.setDefaultTimeout(5000);
        await page.goto(new URL("/animal_talk.html", base).href);
        await page.locator("#join-helper").click();
        await page.locator("#teach").waitFor();
        const session = await page.evaluate(() => sessionStorage.getItem("animal_talk-player"));
        players.push({context, page, session});
        page.on("console", message => {
            if (message.type() === "warning" || message.type() === "error")
                results.console.push({case: currentCase, player: i, message: message.text()});
        });
        page.on("response", async response => {
            if (/\/animal_talk\/tap\/[12]$/.test(response.url())) {
                const test = currentCase;
                try {
                    results.taps.push({case: test, player: i, reply: await response.json()});
                } catch {
                    results.taps.push({case: test, player: i, status: response.status()});
                }
            }
        });
    }
}

async function click(selector, player = 0) {
    await players[player].page.locator(selector).click();
}

async function teach(count) {
    await join(count);
    await click("#teach");
    const state = await phase("lesson");
    const activeSlots = state.sessions.flatMap((session, slot) => session ? [slot] : []);
    assert.equal(activeSlots.length, count);
    assert.deepEqual(new Set(state.events.map(event => event.player)), new Set(activeSlots));
    for (const {page, session} of players) {
        const pads = new Set(state.events.filter(event => state.sessions[event.player] === session).map(event => event.pad));
        assert.ok(pads.size > 0, "A participating browser has no assigned note");
        for (const pad of pads)
            await page.locator("#pads button").nth(pad).waitFor();
    }
    return state;
}

async function report() {
    const {page, session} = players[0];
    const response = await page.request.post(new URL("/animal_talk/report", base).href, {data: session});
    return response.json();
}

async function playPerformance({skip = [], offsets = {}, extra = [], timingError = 0} = {}) {
    await click("#play");
    const state = await phase("count_in");
    const taps = players.map(() => []);
    for (const [index, event] of state.events.entries()) {
        if (skip.includes(index)) continue;
        const player = players.findIndex(client => client.session === state.sessions[event.player]);
        assert.ok(player >= 0);
        taps[player].push({
            pad: event.pad,
            at: state.hostTime + (state.backing_start + event.offset - state.audible) / framesPerMs +
                (offsets[index] ?? timingError) / settings.speed
        });
    }
    for (const {player, pad, atMs} of extra) {
        taps[player].push({pad, at: state.hostTime + (state.backing_start - state.audible) / framesPerMs +
                                   atMs / settings.speed});
    }
    const performance = {case: currentCase, attempt: state.attempt, backingStart: state.backing_start,
                         toleranceFrames: state.tolerance, events: state.events, taps};
    results.performances.push(performance);
    await Promise.all(players.map(({page}, player) => page.evaluate(actions => Promise.all(
        actions.map(({pad, at}) => new Promise(resolve => setTimeout(() => {
            document.querySelectorAll("#pads button")[pad].click();
            resolve();
        }, Math.max(0, at - Date.now()))))), taps[player])));
    const result = await until("score report", async () => {
        const result = await report();
        return result.result === "complete" && result.round_id === state.attempt && result;
    });
    const done = await snapshot();
    assert.equal(done.attempt, state.attempt);
    if (done.first_tap_phase)
        performance.firstTap = {phase: done.first_tap_phase,
                                offsetMs: (done.first_tap_frame - state.backing_start) * 1000 / settings.rate};
    return {result, performance};
}

async function runCase(name, run) {
    currentCase = name;
    try {
        const evidence = await run();
        results.cases.push({name, passed: true, evidence});
        console.log("PASS", name);
    } catch (error) {
        results.cases.push({name, passed: false, error: error.message, evidence: error.actual});
        console.log("FAIL", name, error.message);
    }
    await writeFile(options.output, JSON.stringify(results, null, 2));
}

function assertEqual(actual, expected, message) {
    assert.deepEqual(actual, expected, message);
}

async function endurance() {
    const initial = await teach(6);
    const layout = state => state.events.map(({player, pad}) => [player, pad]);
    let previousAttempt = initial.attempt;
    async function repeatClick(selector, cycle, complete) {
        try {
            await click(selector);
            return await complete();
        } catch (error) {
            const state = await snapshot();
            if (!state.sessions.includes(players[0].session)) throw error;
            results.enduranceRecoveries.push({cycle, selector, phase: state.phase, error: error.message});
            await players[0].page.reload();
            await click(selector);
            return complete();
        }
    }
    for (let i = 0; i < Number(options.repeats); ++i) {
        await repeatClick("#demo", i + 1, () => phase("ready"));
        const done = await repeatClick("#play", i + 1, () => until("new attempt result", async () => {
            const state = await snapshot();
            return state.phase === "result" && state.attempt !== previousAttempt && state;
        }));
        assertEqual(done.sessions, initial.sessions, "Player slots changed during repeated attempts");
        assertEqual(layout(done), layout(initial), "Pad assignments changed during repeated attempts");
        assert.equal(done.pending_notes, 0, "A note remained active after feedback");
        const result = await report();
        assert.equal(result.round_id, done.attempt, "A retry returned a stale score");
        assert.deepEqual([result.score.matched, result.score.extra], [0, 0], "A retry retained a previous tap");
        previousAttempt = done.attempt;
    }
    assert.equal(results.enduranceRecoveries.length, 0,
                 "Completed " + options.repeats + " cycles with a browser reload recorded in enduranceRecoveries");
    return {repeats: Number(options.repeats), round: initial.round};
}

async function perfect(count) {
    await teach(count);
    const {result} = await playPerformance();
    assert.equal(result.score.success, true, JSON.stringify(result.score));
    assert.equal(result.score.extra, 0);
    await phase("lobby");
    return result.score;
}

async function boundary(offset, expectMatch = true) {
    await teach(2);
    const {result, performance} = await playPerformance({offsets: {0: offset}, skip: [1, 2, 3, 4, 5]});
    const firstTap = performance.firstTap;
    const evidence = {targetMs: offset, firstTap, score: result.score};
    assert.equal(firstTap?.phase, offset < 0 ? "count_in" : "response", JSON.stringify(evidence));
    const inTolerance = Math.abs(firstTap.offsetMs) <= performance.toleranceFrames * 1000 / settings.rate;
    assert.equal(inTolerance, expectMatch, "Harness tap arrived in the wrong timing window: " + JSON.stringify(evidence));
    assert.equal(result.score.timing_ms[0] !== null, expectMatch, JSON.stringify(evidence));
    assert.equal(result.score.extra, 0, JSON.stringify(evidence));
    return evidence;
}

async function lostTapReply() {
    const state = await teach(3);
    const first = state.events[0];
    const {page} = players.find(player => player.session === state.sessions[first.player]);
    let dropped;
    const requests = [];
    await page.route("**/animal_talk/tap/" + (first.pad + 1), async route => {
        requests.push(route.request().headers()["x-animal-talk-action"]);
        if (dropped) return route.continue();
        dropped = await (await route.fetch()).json();
        await route.abort("connectionreset");
    });
    const {result} = await playPerformance({offsets: {0: -50}});
    assert.equal(dropped?.tap, "matched", "The discarded reply must come from an accepted tap");
    assert.ok(requests[0]);
    assert.ok(requests.slice(1).includes(requests[0]), "The browser did not retry the same action");
    assertEqual([result.score.matched, result.score.extra], [6, 0], JSON.stringify(result.score));
    return {dropped, score: result.score};
}

async function temporaryOffline() {
    await teach(3);
    const {context, page, session} = players[1];
    const requests = [];
    page.on("request", request => {
        if (request.url().endsWith("/animal_talk/demo")) requests.push(request.headers()["x-animal-talk-action"]);
    });
    await context.setOffline(true);
    await click("#demo", 1);
    await until("offline action", () => requests.length > 0);
    await sleep(Number(options["offline-ms"]));
    assert.ok(await page.locator("#pads").isVisible(), "Phone hid the pads while offline");
    await context.setOffline(false);
    for (const player of players)
        await player.page.getByText("Demonstration complete.", {exact: true}).waitFor();
    const recovered = await snapshot();
    assert.ok(recovered.sessions.includes(session));
    assert.ok(requests[0] && requests.length > 1 && requests.every(id => id === requests[0]));
    return {attempts: requests.length, controllerSessions: recovered.sessions.filter(Boolean).length};
}

async function idleStatusRequests() {
    await teach(3);
    let statuses = 0;
    for (const {page} of players)
        page.on("request", request => { if (request.url().endsWith("/animal_talk/status")) ++statuses; });
    await sleep(900);
    assert.equal(statuses, 0, "Browsers polled status during an idle lesson");
    return {statuses};
}

async function actionButtonsDuringRetry() {
    await teach(3);
    const {page} = players[0];
    let firstRequest = true;
    let retryArrived = false;
    let releaseRetry;
    const heldReply = new Promise(resolve => { releaseRetry = resolve; });
    await page.route("**/animal_talk/demo", async route => {
        const first = firstRequest;
        firstRequest = false;
        const response = await route.fetch();
        if (first) return route.abort("connectionreset");
        retryArrived = true;
        await heldReply;
        return route.fulfill({response});
    });
    try {
        await click("#demo");
        await until("retried demonstration", () => retryArrived);
        assert.ok(await page.locator("#play").isDisabled(), "Play appeared available while the demo retry was pending");
    } finally {
        releaseRetry();
    }
    await page.getByText("Demonstration complete.", {exact: true}).waitFor();
    await click("#play");
    await phase("result");
}

async function superTap(attemptPhase) {
    await teach(2);
    const admin = await browser.newPage();
    try {
        await admin.goto(new URL("/animal_talk_calibration.html", base).href);
        const button = admin.getByRole("button", {name: "Super tap"});
        await button.click();
        await admin.getByText("Start a lesson attempt before using Super tap.", {exact: true}).waitFor();

        await click("#play");
        await phase("result");
        const failed = await report();
        assert.deepEqual([failed.score.matched, failed.score.success, failed.score.super_tap], [0, false, false]);

        await click("#play");
        const attempt = await phase(attemptPhase);
        await button.click();
        await admin.getByText("Super tap accepted. This attempt will succeed when the music ends.", {exact: true}).waitFor();
        await phase("reward");
        await phase("reveal");
        await phase("lobby");
        const completed = await report();
        assert.equal(completed.round_id, attempt.attempt);
        assert.deepEqual([completed.score.matched, completed.score.extra, completed.score.missed], [0, 0, attempt.events.length]);
        assert.equal(completed.score.success, true);
        assert.equal(completed.score.super_tap, true);
        await admin.getByRole("button", {name: "Reload palettes"}).click();
        await admin.getByText("1 of 1 words learned.").waitFor();
        return completed.score;
    } finally {
        await admin.close();
    }
}

try {
    if (["all", "play"].includes(options.only)) {
        for (let count = 2; count <= 6; ++count)
            await runCase("perfect performance with " + count + " players", () => perfect(count));
        await runCase("first note targeted 70 ms before backing", () => boundary(-70));
        await runCase("first note targeted 35 ms after backing", () => boundary(35));
        await runCase("tap outside first note tolerance during count-in", () => boundary(-220, false));
        await runCase("simultaneous and closely spaced taps", async () => {
            await teach(3);
            const state = await snapshot();
            const first = state.events[0];
            const other = players.findIndex(client => client.session === state.sessions[first.player]);
            const {result} = await playPerformance({extra: [
                {player: other, pad: first.pad, atMs: 120}, {player: other, pad: first.pad, atMs: 128}
            ]});
            assertEqual([result.score.matched, result.score.extra], [6, 2], JSON.stringify(result.score));
            await phase("lobby");
            return result.score;
        });
        if (options.plan !== "{}") await runCase("custom performance", async () => {
            await teach(6);
            return (await playPerformance(plan)).result.score;
        });
    }
    if (["all", "network"].includes(options.only)) {
        await runCase("lost tap reply retries without a duplicate", lostTapReply);
        await runCase("action retry across temporary network interruption", temporaryOffline);
        await runCase("idle lesson does not poll status", idleStatusRequests);
        await runCase("action buttons wait for a pending retry", actionButtonsDuringRetry);
    }
    if (["all", "admin"].includes(options.only)) {
        await runCase("Super tap during the count-in", () => superTap("count_in"));
        await runCase("Super tap during the response", () => superTap("response"));
    }
    if (["all", "endurance"].includes(options.only))
        await runCase("repeated demonstration and response", endurance);
    if (Number(options.traffic) > 0) await runCase("concurrent status traffic", async () => {
        await teach(6);
        await click("#demo");
        await phase("demo");
        const total = await Promise.all(players.map(({page, session}) => page.evaluate(async ({session, bursts}) => {
            let unavailable = 0;
            for (let i = 0; i < bursts; ++i) {
                const replies = await Promise.all(Array.from({length: 6}, () =>
                    fetch("/animal_talk/status", {method: "POST", body: session}).catch(() => null)));
                unavailable += replies.filter(reply => !reply?.ok).length;
            }
            return unavailable;
        }, {session, bursts: Number(options.traffic)})));
        const unavailable = total.reduce((sum, n) => sum + n, 0);
        await phase("ready");
        assertEqual(unavailable, 0, "Status requests failed during concurrent traffic");
        return {requests: Number(options.traffic) * 36, unavailable};
    });
} finally {
    try {
        await cleanup();
    } finally {
        await browser.close();
        await writeFile(options.output, JSON.stringify(results, null, 2));
    }
}
if (results.cases.some(test => !test.passed)) process.exitCode = 1;
