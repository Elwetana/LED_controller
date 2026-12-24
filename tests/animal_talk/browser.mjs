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
const specialFixtures = ["selection", "entish", "scoring", "reward", "count-in-tail"];
assert.ok(["all", "play", "feedback", "network", "endurance", "traffic", "admin", "unlock", ...specialFixtures].includes(options.only),
          "Unknown test group");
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
const fixture = specialFixtures.includes(options.only) ? options.only : "performance";
assert.equal(settings.fixture ?? "performance", fixture, `This browser test group needs server.py --fixture ${fixture}`);
results.settings = settings;
const framesPerMs = settings.rate * settings.speed / 1000;
const browser = await chromium.launch({executablePath: process.env.PLAYWRIGHT_CHROMIUM_EXECUTABLE || undefined});
let players = [];
let currentCase = "";

async function unlockGame() {
    const page = await browser.newPage({baseURL: base.href});
    try {
        await page.goto(base.href);
        await page.getByRole("button", {name: "Mystery?", exact: true}).click();
        await page.waitForURL(new URL("/animal_talk.html", base).href);
        if (await page.locator("animal-talk-panel").count()) {
            assert.notEqual(options.only, "unlock", "Start a fresh fixture server to test the locked game");
            return;
        }

        assert.equal((await (await page.request.get("/__animal_talk_test__/settings")).json()).source, "embers");
        const status = await page.request.post("/animal_talk/status", {data: "0".repeat(32)});
        assert.equal(status.status(), 403);
        assert.deepEqual(await status.json(), {result: "locked"});
        const stream = await page.request.get("/animal_talk/events/" + "0".repeat(32));
        assert.equal(stream.status(), 403);

        const password = page.getByLabel("Password");
        await password.fill("wrong answer");
        await page.getByRole("button", {name: "Unlock", exact: true}).click();
        await page.getByRole("alert").waitFor();
        const lockedPage = await page.request.get("/animal_talk.html");
        assert.equal(lockedPage.headers()["cache-control"], "no-store");
        assert.ok((await lockedPage.text()).includes('name="password"'));

        await password.fill(" aNiMalTaLK ");
        await page.getByRole("button", {name: "Unlock", exact: true}).click();
        await page.waitForURL(new URL("/animal_talk.html", base).href);
        await page.locator("#join-form").waitFor();
        assert.equal((await (await page.request.get("/__animal_talk_test__/settings")).json()).source, "animal_talk");
        const other = await browser.newPage();
        try {
            await other.goto(new URL("/animal_talk.html", base).href);
            await other.locator("#join-form").waitFor();
        } finally {
            await other.close();
        }
        console.log("PASS Mystery gate, cached menu route and shared unlock");
    } finally {
        await page.close();
    }
}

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

async function join(count, clueAnswer) {
    await cleanup();
    for (let i = 0; i < count; ++i) {
        const context = await browser.newContext();
        const page = await context.newPage();
        page.setDefaultTimeout(5000);
        await page.goto(new URL("/animal_talk.html", base).href);
        if (i === 0 && clueAnswer) {
            await page.locator("#clue-answer").fill(clueAnswer);
            await page.locator("#join-form button[type=submit]").click();
        } else {
            await page.locator("#join-helper").click();
        }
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
    await players[0].page.getByRole("button", {name: "Lesson", exact: true}).click();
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

function completedReport(attempt) {
    return until("score report", async () => {
        const result = await report();
        return result.result === "complete" && result.round_id === attempt && result;
    });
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
    const result = await completedReport(state.attempt);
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
    const {result} = await playPerformance({timingError: -20});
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

async function afterBackingStarts() {
    const lesson = await teach(2);
    const first = lesson.events[0];
    const {page} = players.find(player => player.session === lesson.sessions[first.player]);
    await page.evaluate(pad => {
        const status = document.querySelector("#status");
        const observer = new MutationObserver(() => {
            if (status.textContent !== "Your turn.") return;
            observer.disconnect();
            document.querySelectorAll("#pads button")[pad].click();
        });
        observer.observe(status, {childList: true});
    }, first.pad);
    await click("#play");
    const state = await phase("count_in");
    const result = await completedReport(state.attempt);
    const done = await snapshot();
    const offset = done.first_tap_frame - state.backing_start;
    assert.equal(done.first_tap_phase, "response");
    assert.ok(offset >= 0 && offset <= state.tolerance, "Harness tap arrived outside the response tolerance");
    assert.notEqual(result.score.timing_ms[0], null);
    return {offsetMs: offset * 1000 / settings.rate, score: result.score};
}

function validateTimeline(result, performance, noteNumbers = [1, 2, 3, 1, 2, 3]) {
    const {score, timeline} = result;
    assert.deepEqual(timeline.expected.map(({frame, player}) => [frame, player]),
                     performance.events.map(({offset, player}) => [offset, player]));
    assert.deepEqual(timeline.expected.map(note => note.number), noteNumbers);
    assert.equal(timeline.expected.filter(note => note.matched).length, score.matched);
    assert.equal(timeline.played.length, score.matched + score.extra);
    assert.ok(timeline.played.every((note, i, notes) => i === 0 || note.frame >= notes[i - 1].frame));
}

async function feedbackOn(player, result, lesson) {
    const {page, session} = players[player];
    const playerSlot = lesson.sessions.indexOf(session);
    await page.locator("#performance-feedback").waitFor();
    const expected = result.timeline.expected.filter(note => note.player === playerSlot);
    const matched = expected.filter(note => note.matched).length;
    assert.equal(await page.locator("#performance-group").textContent(),
                 "Group: " + result.score.matched + "/" + result.score.expected + " matched");
    assert.equal(await page.locator("#performance-you").textContent(),
                 "You: " + matched + "/" + expected.length + " matched");

    const rows = {};
    for (const row of ["expected", "played"]) {
        rows[row] = await page.locator(".performance-" + row + " .performance-note").evaluateAll(notes => {
            const origin = notes[0]?.closest(".performance-track").getBoundingClientRect().left;
            return notes.map(note => {
                const rect = note.getBoundingClientRect();
                return {
                    number: Number(note.textContent), frame: Number(note.dataset.frame),
                    player: Number(note.dataset.player), lane: Number(note.dataset.lane),
                    mine: note.classList.contains("is-mine"),
                    sharedOnset: note.classList.contains("shared-onset"),
                    colour: note.style.getPropertyValue("--performance-note-colour").trim(),
                    x: rect.left - origin, width: rect.width
                };
            });
        });
        assert.deepEqual(rows[row].map(({number, frame, player, mine, colour}) =>
            ({number, frame, player, mine, colour})), result.timeline[row].map(note => ({
            number: note.number, frame: note.frame, player: note.player,
            mine: note.player === playerSlot, colour: note.colour
        })));
        assert.ok(rows[row].every(note => note.width >= 20));
        const laneEnds = new Map();
        for (const note of [...rows[row]].sort((a, b) => a.x - b.x)) {
            assert.ok(note.x + 0.1 >= (laneEnds.get(note.lane) ?? 0), "Notes overlap in the same lane");
            laneEnds.set(note.lane, note.x + note.width);
        }
    }

    const [first, second] = rows.expected;
    const scale = (second.x - first.x) / (second.frame - first.frame);
    assert.ok(scale > 0);
    for (const note of [...rows.expected, ...rows.played])
        assert.ok(Math.abs(note.x - (first.x + (note.frame - first.frame) * scale)) < 1,
                  "Note does not use the shared continuous time axis");
    return rows;
}

async function numberedPerformance() {
    const lesson = await teach(6);
    const labels = await Promise.all(players.map(({page}) => page.locator("#pads button:visible").allTextContents()));
    assert.deepEqual(labels.flat().sort(), ["1", "1", "2", "2", "3", "3"]);
    for (const [i, event] of lesson.events.entries()) {
        const player = players.findIndex(client => client.session === lesson.sessions[event.player]);
        assert.equal(labels[player][event.pad], String(i % 3 + 1));
    }
    const {result, performance} = await playPerformance({timingError: -20});
    validateTimeline(result, performance);
    assert.equal(result.score.success, true);
    assert.equal(result.score.extra, 0);
    for (const number of [1, 2, 3]) {
        const assigned = result.timeline.expected.filter(note => note.number === number);
        assert.equal(new Set(assigned.map(note => note.colour)).size, 2);
    }
    await phase("lobby");
    for (const {page} of players) assert.equal(await page.locator("#performance-feedback").isVisible(), false);
    return result.score;
}

async function failedPerformanceFeedback() {
    const lesson = await teach(3);
    const playerFor = index => players.findIndex(client => client.session === lesson.sessions[lesson.events[index].player]);
    const {page} = players[0];
    await page.setViewportSize({width: 200, height: 720});
    const pads = await Promise.all(players.map(({page}) => page.locator("#pads button:visible").allTextContents()));
    const {result, performance} = await playPerformance({
        skip: [3, 4], offsets: {0: -70, 1: 120, 2: -120, 5: 35},
        extra: [
            {player: playerFor(0), pad: lesson.events[0].pad, atMs: 660},
            {player: playerFor(1), pad: lesson.events[1].pad, atMs: 660},
            {player: playerFor(0), pad: lesson.events[0].pad, atMs: 668}
        ]
    });
    assert.equal(result.score.success, false);
    assert.ok(result.score.missed > 0 && result.score.extra >= 3);
    validateTimeline(result, performance);
    const {expected, played} = result.timeline;
    assert.equal(played[0].number, expected[0].number);
    assert.ok(played[0].frame < 0, "An accepted early tap should precede the backing start");
    assert.deepEqual(played.slice(1, 3).map(note => note.number), [3, 2]);
    assert.ok(played.some(note => note.number === 3 && note.frame > expected[5].frame), "Missing late tap");
    assert.ok(played.some((note, i) => i > 0 && note.frame - played[i - 1].frame <= settings.rate / 25),
              "The close inputs did not reach the controller together");

    await phase("result");
    await Promise.all(players.map((_, player) => feedbackOn(player, result, lesson)));
    const scroll = page.locator(".performance-scroll");
    await scroll.scrollIntoViewIfNeeded();
    const positions = () => scroll.evaluate(scroll => {
        const elements = [".performance-expected .performance-note", ".performance-played .performance-note", ".performance-beats"]
            .map(selector => scroll.querySelector(selector));
        return {offset: scroll.scrollLeft, left: elements.map(element => element.getBoundingClientRect().left)};
    });
    assert.equal(await scroll.evaluate(element => getComputedStyle(element).scrollbarWidth), "none");
    const bounds = await scroll.boundingBox();
    const y = bounds.y + bounds.height / 2;
    const before = await positions();
    await page.mouse.move(bounds.x + bounds.width * 0.75, y);
    await page.mouse.down();
    await page.mouse.move(Math.max(1, bounds.x - 4), y, {steps: 6});
    await page.mouse.up();
    const after = await positions();
    const distance = after.offset - before.offset;
    assert.ok(distance > 0, "Dragging failed to scroll the timeline");
    assert.ok(before.left.every((x, i) => Math.abs(x - after.left[i] - distance) < 1));
    assert.equal(await scroll.evaluate(element => element.classList.contains("is-dragging")), false);

    await scroll.focus();
    await page.keyboard.press("ArrowLeft");
    await until("left arrow scrolls the focused timeline", async () => (await positions()).offset < after.offset);

    await players[1].page.reload();
    await feedbackOn(1, result, lesson);

    // Exercise close taps, exact ties and a post-excerpt onset without browser delivery jitter.
    const tiedReport = structuredClone(result);
    const step = expected[1].frame - expected[0].frame;
    const onsets = [0, Math.round(step * 0.65), step * 3, step * 3, Math.round(step * 3.1),
                    tiedReport.timeline.phrase_frames + settings.rate / 20];
    tiedReport.timeline.played = onsets.map((frame, i) => ({...played[i % played.length], frame}));
    const reconnecting = players[1].page;
    const reportUrl = new URL("/animal_talk/report", base).href;
    await reconnecting.setViewportSize({width: 200, height: 720});
    await reconnecting.route(reportUrl, route => route.fulfill({json: tiedReport}));
    await reconnecting.reload();
    const tiedRows = await feedbackOn(1, tiedReport, lesson);
    const [short, wide, firstTie, secondTie, nearTie, late] = tiedRows.played;
    assert.equal(short.lane, wide.lane, "Close taps with room for their numbers should share a lane");
    assert.equal(wide.width, 36);
    assert.ok(short.width < wide.width && short.width <= wide.x - short.x);
    assert.equal(firstTie.x, secondTie.x);
    assert.notEqual(firstTie.lane, secondTie.lane);
    assert.equal(secondTie.sharedOnset, true);
    assert.ok(nearTie.x > secondTie.x && nearTie.lane > 0);
    assert.equal(nearTie.sharedOnset, false);
    assert.ok(late.x > tiedRows.expected.at(-1).x);
    await reconnecting.unroute(reportUrl);
    await reconnecting.reload();
    await feedbackOn(1, result, lesson);
    await click("#demo");
    await phase("demo");
    await page.locator("#performance-feedback").waitFor({state: "hidden"});
    await phase("ready");
    await feedbackOn(0, result, lesson);

    const [retry] = await Promise.all([
        playPerformance({skip: lesson.events.map((_, i) => i)}),
        phase("count_in").then(() => page.locator("#performance-feedback").waitFor({state: "hidden"}))
    ]);
    assert.notEqual(retry.result.round_id, result.round_id);
    validateTimeline(retry.result, retry.performance);
    assert.deepEqual(retry.result.timeline.played, []);
    assert.deepEqual(retry.result.timeline.expected.map(({matched, ...note}) => note),
                     expected.map(({matched, ...note}) => note));
    await phase("result");
    await feedbackOn(0, retry.result, lesson);
    assert.deepEqual(await Promise.all(players.map(({page}) => page.locator("#pads button:visible").allTextContents())), pads);
    await click("#cancel");
    await phase("lobby");
    await click("#teach");
    await phase("lesson");
    await page.locator("#performance-feedback").waitFor({state: "hidden"});
    return {first: result, retry: retry.result.score, scroll: distance};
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
        assert.deepEqual(await learnedWords(), [], "The phones showed the new word before the tree spoke it");
        await players[0].page.getByText("Watch and listen to the tree for your new word.", {exact: true}).waitFor();
        await until("the word appears in the shared vocabulary during the ceremony", async () => (await learnedWords()).length === 1);
        assert.equal((await snapshot()).phase, "reveal");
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

function checkSelection(state, round, difficulty, toleranceMs) {
    assert.deepEqual([state.round, state.difficulty, state.tolerance],
                     [round, difficulty, Math.round(toleranceMs * settings.rate / 1000)]);
}

function padAssignments(state) {
    return state.events.map(({player, pad}) => [player, pad]);
}

async function differentLesson(round, difficulty, tolerance) {
    await click("#different-lesson");
    const changed = await until("different lesson " + round, async () => {
        const state = await snapshot();
        return state.round === round && state.phase === "lesson" && state;
    });
    checkSelection(changed, round, difficulty, tolerance);
    for (const {page} of players) await page.locator("#performance-feedback").waitFor({state: "hidden"});
    assert.equal((await report()).result, "pending");
    return changed;
}

async function learnedWords() {
    const {page, session} = players[0];
    const response = await page.request.post(new URL("/animal_talk/vocabulary", base).href, {data: session});
    const vocabulary = await response.json();
    assert.equal(vocabulary.result, "ok");
    return vocabulary.words.map(word => word.id).sort();
}

async function skipAndRetryLessons() {
    const initial = await teach(2);
    checkSelection(initial, 20, 1, 100);
    await click("#play");
    const first = await phase("count_in");
    for (const {page} of players) await page.locator("#different-lesson").waitFor({state: "hidden"});
    const {page, session} = players[0];
    const denied = await page.request.post(new URL("/animal_talk/different_lesson", base).href, {data: session});
    assert.equal(denied.status(), 409);

    await phase("result");
    assert.equal((await completedReport(first.attempt)).score.success, false);
    const failed = await snapshot();
    assert.ok(failed.tolerance > initial.tolerance);
    await click("#play");
    const retry = await phase("count_in");
    assert.equal(retry.round, initial.round);
    assert.equal(retry.tolerance, failed.tolerance);
    assert.deepEqual(padAssignments(retry), padAssignments(initial));
    await phase("result");

    await click("#cancel");
    await phase("lobby");
    await click("#teach");
    checkSelection(await phase("lesson"), 20, 1, 100);
    await click("#play");
    await phase("result");
    for (const {page} of players) await page.locator("#performance-feedback").waitFor();

    await differentLesson(10, 1, 70);
    for (const {page} of players) {
        await page.locator("#pads button:nth-child(2)").waitFor({state: "hidden"});
        assert.equal(await page.locator("#pads button:visible").count(), 1);
    }
    await differentLesson(30, 2, 85);
    await differentLesson(90, 5, 85);
    await differentLesson(20, 1, 100);
    await until("a split pad after changing lessons in the waiting phase", async () => {
        const secondPads = await Promise.all(players.map(({page}) => page.locator("#pads button:nth-child(2)").isVisible()));
        return secondPads.filter(Boolean).length === 1;
    });
    assert.deepEqual(await learnedWords(), []);
    return {selected: [20, 10, 30, 90, 20], retryTolerance: retry.tolerance};
}

async function difficultyProgression() {
    let active = await teach(2);
    const progression = [[20, 1, 100], [10, 1, 70], [30, 2, 85], [90, 5, 85]];
    for (const [index, round] of progression.entries()) {
        checkSelection(active, ...round);
        await click("#play");
        const attempt = await phase("count_in");
        const override = await fetch(new URL("/animal_talk/admin/super_tap", base), {method: "POST"});
        assert.equal((await override.json()).result, "ok");
        const completed = await completedReport(attempt.attempt);
        assert.equal(completed.config_round, round[0]);
        assert.equal(completed.score.success, true);
        await phase("lobby");
        assert.equal((await learnedWords()).length, index + 1);
        await click("#teach");
        active = await phase("lesson");
    }

    checkSelection(active, 20, 1, 100);
    const before = await learnedWords();
    await differentLesson(10, 1, 70);
    assert.deepEqual(await learnedWords(), before);
    return {completed: progression.map(round => round[0]), repeated: active.round, preservedWords: before.length};
}

async function noDifferentLesson() {
    checkSelection(await teach(6), 1, 1, 100);
    const {page, session} = players[0];
    assert.equal(await page.locator("#different-lesson").isDisabled(), true);
    const response = await page.request.post(new URL("/animal_talk/different_lesson", base).href, {data: session});
    assert.equal(response.status(), 409);
    assert.equal((await response.json()).result, "no_alternative");
    return {players: 6, compatibleRounds: 1};
}

async function shortLessonsWithFivePlayers() {
    checkSelection(await teach(5), 6, 1, 100);
    await differentLesson(20, 1, 100);
    const first = await differentLesson(10, 1, 70);

    async function checkSitOut(state) {
        const participants = new Set(state.events.map(event => state.sessions[event.player]));
        assert.equal(state.sessions.filter(Boolean).length, 5);
        assert.equal(participants.size, 4);
        const sittingOut = players.findIndex(client => !participants.has(client.session));
        assert.ok(sittingOut >= 0);
        await players[sittingOut].page.getByText("You’re sitting out this lesson.", {exact: true}).waitFor();
        await players[sittingOut].page.locator("#pads").waitFor({state: "hidden"});
        return sittingOut;
    }

    const sittingOut = await checkSitOut(first);
    await click("#play", sittingOut);
    await phase("result");
    const retry = await playPerformance();
    assert.deepEqual(padAssignments(retry.performance), padAssignments(first));
    assert.equal(retry.result.score.expected, 4);
    assert.equal(retry.result.score.matched, 4);
    assert.equal(retry.result.score.success, true);
    await phase("lobby");

    await click("#teach");
    const full = await phase("lesson");
    checkSelection(full, 6, 1, 100);
    assert.equal(new Set(full.events.map(event => event.player)).size, 5);
    for (const {page} of players) await page.locator("#pads button").first().waitFor();
    await differentLesson(20, 1, 100);
    await differentLesson(10, 1, 70);
    await checkSitOut(await differentLesson(30, 2, 85));
    return {shortRounds: [10, 30], fullRound: 6, score: retry.result.score};
}

async function entishSpeech() {
    await join(2, "test");
    assert.deepEqual(await learnedWords(), []);
    const {page} = players[0];
    await page.locator("#vocabulary summary").click();
    await click("#show");
    await phase("showing");
    await phase("lobby");

    await click("#teach");
    await phase("lesson");
    await click("#play");
    await phase("count_in");
    const override = await fetch(new URL("/animal_talk/admin/super_tap", base), {method: "POST"});
    assert.equal((await override.json()).result, "ok");
    await phase("reveal");
    assert.deepEqual(await learnedWords(), []);
    await phase("lobby");
    const [word] = await learnedWords();
    assert.ok(["HOME", "WATER"].includes(word));

    await click("#show");
    await phase("showing");
    await phase("lobby");
    assert.deepEqual(await learnedWords(), [word]);

    const grant = await fetch(new URL("/animal_talk/admin/grant", base), {method: "POST"});
    const granted = await grant.json();
    assert.deepEqual([granted.result, granted.phase, granted.learned], ["ok", "reveal", 1]);
    await phase("lobby");
    assert.deepEqual(await learnedWords(), ["HOME", "WATER"]);

    const entries = page.locator("#words").getByRole("button");
    await until("both vocabulary entries are visible", async () => (await entries.count()) === 2);
    for (const [id, label, sameColour] of [["WATER", "Water (TEAL)", true], ["HOME", "Home (RED + TEAL)", false]]) {
        const row = page.locator("#words").getByRole("button", {name: label, exact: true});
        const colours = await row.locator(".swatch").evaluateAll(
            swatches => swatches.map(swatch => getComputedStyle(swatch).backgroundColor)
        );
        assert.equal(colours.length, 2);
        assert.equal(colours[0] === colours[1], sameColour);
        assert.equal(await row.getAttribute("type"), "button");
        await until(label + " can be previewed", () => row.isEnabled());
        const [response] = await Promise.all([
            page.waitForResponse(reply => new URL(reply.url()).pathname === "/animal_talk/word/" + id),
            sameColour ? row.locator(".swatch").first().click() : row.press("Enter")
        ]);
        const preview = await response.json();
        assert.deepEqual([preview.result, preview.phase], ["ok", "word_preview"]);
        await phase("lobby");
    }
    return {learned: await learnedWords()};
}

async function rewardExcerpts() {
    let lesson = await teach(2);
    for (let round = 1; round <= 4; ++round) {
        assert.equal(lesson.round, round);
        const words = await learnedWords();
        await click("#demo");
        await phase("demo");
        await phase("ready");
        const {result} = await playPerformance();
        assert.equal(result.config_round, round);
        assert.equal(result.score.matched, lesson.events.length);
        assert.equal(result.score.success, true);
        await phase("reward");
        assert.deepEqual(await learnedWords(), words, "The reward revealed the word early");
        await phase("reveal");
        await phase("lobby");
        assert.equal((await learnedWords()).length, round);
        if (round < 4) {
            await click("#teach");
            lesson = await phase("lesson");
        }
    }
    return {rounds: 4, words: await learnedWords()};
}

async function countInAfterRelease() {
    await teach(2);
    await click("#demo");
    await phase("demo");
    const ready = await phase("ready");
    assert.ok(ready.pending_notes > 0, "The demonstration release must still be playing");
    await click("#play");
    const attempt = await phase("count_in");
    await phase("result");
    return {demoExcerptEnd: ready.section_end, attemptBackingStart: attempt.backing_start};
}

async function playerAnimalHeading() {
    const rawAnswer = "Té  St";
    await join(2, rawAnswer);
    const {page} = players[0];
    await page.setViewportSize({width: 320, height: 720});
    const animal = page.locator("#animal-talk-animal");
    await animal.waitFor();
    assert.equal(await animal.textContent(), rawAnswer);
    assert.equal(await players[1].page.locator("#animal-talk-animal").isVisible(), false);

    const heading = await animal.evaluate(element => {
        const title = element.parentElement;
        const text = document.createRange();
        text.selectNodeContents(title.firstChild);
        const textBounds = text.getBoundingClientRect();
        const labelBounds = element.getBoundingClientRect();
        return {sameLine: labelBounds.left >= textBounds.right && labelBounds.top < textBounds.bottom,
                smaller: parseFloat(getComputedStyle(element).fontSize) < parseFloat(getComputedStyle(title).fontSize)};
    });
    assert.deepEqual(heading, {sameLine: true, smaller: true});

    await page.reload();
    await animal.waitFor();
    assert.equal(await animal.textContent(), rawAnswer);
    await click("#leave");
    await animal.waitFor({state: "hidden"});
    await click("#join-helper");
    await page.locator("#teach").waitFor();
    assert.equal(await animal.isVisible(), false);
    return heading;
}

async function scoringPerformance({matched, success, sameSequence, skip = [], offsets = {}, extraTap, reversePair}) {
    const lesson = await teach(3);
    const first = lesson.events[0];
    const player = players.findIndex(client => client.session === lesson.sessions[first.player]);
    const extra = extraTap ? [{player, pad: first.pad, atMs: first.offset * 1000 / settings.rate + 120}] : [];
    if (reversePair) {
        const stepMs = (lesson.events[3].offset - lesson.events[2].offset) * 1000 / settings.rate;
        offsets = {2: stepMs, 3: -stepMs};
    }
    const {result, performance} = await playPerformance({skip, offsets, extra, timingError: -15});
    validateTimeline(result, performance, [1, 2, 1, 1, 2, 1, 2, 1]);
    const {score, timeline} = result;
    assert.deepEqual([score.expected, score.matched, score.success, score.super_tap], [8, matched, success, false]);
    assert.equal(timeline.played.length, score.expected - skip.length + extra.length);
    const pairs = events => events.map(({number, colour}) => [number, colour]);
    if (sameSequence) assert.deepEqual(pairs(timeline.played), pairs(timeline.expected));
    else assert.notDeepEqual(pairs(timeline.played), pairs(timeline.expected));
    if (reversePair) {
        assert.deepEqual(timeline.played.map(note => note.number), timeline.expected.map(note => note.number));
        assert.equal(timeline.played[2].colour, timeline.expected[3].colour);
        assert.equal(timeline.played[3].colour, timeline.expected[2].colour);
        assert.notEqual(timeline.played[2].colour, timeline.played[3].colour);
    }

    if (success) {
        assert.equal((await phase("reward")).tolerance, lesson.tolerance);
        await phase("reveal");
        await phase("lobby");
        assert.equal((await learnedWords()).length, 1);
    } else {
        assert.ok((await phase("result")).tolerance > lesson.tolerance);
        assert.deepEqual(await learnedWords(), []);
    }
    return score;
}

try {
    await unlockGame();
    if (["all", "play"].includes(options.only)) {
        for (let count = 2; count <= 6; ++count)
            await runCase("perfect performance with " + count + " players", () => perfect(count));
        await runCase("different lesson requires a compatible alternative", noDifferentLesson);
        await runCase("first note targeted 70 ms before backing", () => boundary(-70));
        await runCase("first note after backing starts", afterBackingStarts);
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
    if (["all", "feedback"].includes(options.only)) {
        await runCase("original animal appears beside the heading and survives refresh", playerAnimalHeading);
        await runCase("numbered shared pitches and a correct performance", numberedPerformance);
        await runCase("failed timeline, personal highlights, scrolling and retry", failedPerformanceFeedback);
    }
    if (["all", "admin"].includes(options.only)) {
        await runCase("Super tap during the count-in", () => superTap("count_in"));
        await runCase("Super tap during the response", () => superTap("response"));
    }
    if (options.only === "selection") {
        await runCase("failed retries and cycling through different lessons", skipAndRetryLessons);
        await runCase("round difficulty progression and repetitions", difficultyProgression);
        await runCase("five players can play short lessons with one player sitting out", shortLessonsWithFivePlayers);
    }
    if (options.only === "entish") {
        await runCase("Entish clues, spoken word reveals and vocabulary row previews", entishSpeech);
    }
    if (options.only === "reward") {
        await runCase("reward bounds and defaults across four lessons", rewardExcerpts);
    }
    if (options.only === "count-in-tail") {
        await runCase("immediate attempt after a demonstration with a long release", countInAfterRelease);
    }
    if (options.only === "scoring") {
        const late = {5: 150, 7: 150};
        await runCase("all notes matched with an extra tap", () =>
            scoringPerformance({matched: 8, success: true, sameSequence: false, extraTap: true}));
        await runCase("exact sequence succeeds at 75 percent timing", () =>
            scoringPerformance({matched: 6, success: true, sameSequence: true, offsets: late}));
        await runCase("exact sequence fails below 75 percent timing", () =>
            scoringPerformance({matched: 5, success: false, sameSequence: true, offsets: {1: 150, ...late}}));
        await runCase("wrong colour order fails at 75 percent timing despite the same pitches", () =>
            scoringPerformance({matched: 6, success: false, sameSequence: false, reversePair: true}));
        await runCase("additional tap prevents sequence success at 75 percent timing", () =>
            scoringPerformance({matched: 6, success: false, sameSequence: false, offsets: late, extraTap: true}));
        await runCase("omitted tap prevents sequence success at 75 percent timing", () =>
            scoringPerformance({matched: 6, success: false, sameSequence: false, offsets: late, skip: [7]}));
        await runCase("Super tap still succeeds without a matching performance", () => superTap("count_in"));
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
