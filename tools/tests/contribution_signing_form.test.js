"use strict";

const assert = require("node:assert/strict");
const fs     = require("node:fs");
const path   = require("node:path");
const test   = require("node:test");
const checker = require("../contribution_coverage.js");

const SOURCE     = checker.SHARED_SCOPE;
const SIGNER     = { id: 31011, login: "contributor", type: "User" };
const COLLEAGUE  = { id: 31019, login: "build-maintainer", type: "User" };
const ADOPTER_ID = 31023;
const ISSUE_ID   = 71041;
const NUMBER     = 71;
const TEXTS      = checker.agreement_texts();
const CONTEXT    = { event_name: "issues", run_id: "81041", run_attempt: "1",
    workflow_ref: `${SOURCE.repository}/.github/workflows/contribution-signing.yml@refs/heads/master` };
const API_ROOT = `/repos/${SOURCE.repository}`;
const FORM_PATH = `form-assents/v1.2/${ISSUE_ID}.json`;

function controls()
{
    const registry = checker.empty_registry(SOURCE.repository_id, [SIGNER.id], TEXTS);
    registry.shared_signing = { schema_version: 1, scope_id: SOURCE.id, role: "source", signing_pull_request: 69,
        adopters: [{ repository: "Varinomics/example-project", repository_id: ADOPTER_ID,
            ruleset_id: 71048, shared_ruleset_id: 71049 }] };
    return registry;
}

function acceptance(kind)
{
    const form = fs.readFileSync(path.join(__dirname, "../../.github/ISSUE_TEMPLATE", `cla-${kind}-v1.2.yml`), "utf8");
    const choice = /^      label: (.+)\r?\n      options:\r?\n        - label: (.+)\r?\n          required: true$/m.exec(form);
    assert.ok(choice, "The signing form needs one explicit required acceptance checkbox");
    return `### ${choice[1]}\n\n- [x] ${choice[2]}`;
}

function event(body = acceptance("individual"))
{
    return { action: "opened", repository: { id: SOURCE.repository_id, owner: { id: SOURCE.owner_id } },
        sender: { ...SIGNER }, issue: { id: ISSUE_ID, number: NUMBER, node_id: "synthetic-issue-node",
            html_url: `https://github.com/${SOURCE.repository}/issues/${NUMBER}`, body,
            user: { ...SIGNER }, created_at: "2026-12-10T12:00:00Z" } };
}

function capture(input, api, repository = SOURCE.repository)
{
    return checker.capture_receipt(api, repository, input, CONTEXT, controls(), TEXTS);
}

test("the individual signing form records one authenticated receipt reusable on future adopting-project PRs", async () => {
    const input = event(acceptance("individual").replace(/\n/g, "\r\n") + "\r\n");
    const saved = await capture(input);
    assert.equal(saved.id, `issue-${ISSUE_ID}`);
    assert.equal(saved.github_id, SIGNER.id);
    assert.equal(saved.issue_number, input.issue.number);
    assert.equal(saved.assent_text, input.issue.body);
    assert.equal(saved.created_at, input.issue.created_at);
    assert.equal(saved.agreement_identifier, "Varinomics-ICLA-1.2");
    assert.equal(checker.text_digest(saved.agreement_text), saved.agreement_sha256);
    assert.throws(() => checker.validate_receipt({ ...saved, issue_url: saved.issue_url + "0" }, controls(), TEXTS),
        /creation event/);

    const shared = { registry: controls(), receipts: [saved] };
    const adopter = checker.empty_registry(ADOPTER_ID, [SIGNER.id], TEXTS);
    for (const number of [27, 38]) {
        const pull = { number, head: { sha: number.toString(16).padStart(40, "0") } };
        assert.equal(checker.evaluate_coverage(pull, [{ github_id: SIGNER.id }], adopter, [], shared).coverage_ok, true);
    }
});

test("the corporate signing form retains the entity and authority and resolves optional named contributors", async () => {
    const body = `${acceptance("corporate")}\n\n### Legal entity\n\nBuild Systems Ltd\n\n### Signing role\n\nDirector`;
    const event_without_authors = event(`${body}\n\n### Additional authors\n\n_No response_`);
    assert.deepEqual((await capture(event_without_authors)).authorized_authors, []);
    const api = { request: async (method, route) => {
        assert.equal(method, "GET");
        assert.equal(route, `/users/${COLLEAGUE.login}`);
        return COLLEAGUE;
    } };
    const saved = await capture(event(`${body}\n\n### Additional authors\n\n@${COLLEAGUE.login}`), api);
    assert.equal(saved.agreement_identifier, "Varinomics-CCLA-1.2");
    assert.equal(saved.company, "Build Systems Ltd");
    assert.equal(saved.role, "Director");
    assert.deepEqual(saved.authorized_authors, [{ input: `@${COLLEAGUE.login}`, github_id: COLLEAGUE.id,
        login: COLLEAGUE.login, account_type: "User" }]);
    await assert.rejects(capture(event(body.replace("Director", "_No response_"))), /signing role/);
});

test("administrative corrections and corporate authority endings apply to form receipts", async () => {
    const body = `${acceptance("corporate")}\n\n### Legal entity\n\nBuild Systems Ltd\n\n### Signing role\n\nDirector`;
    const individual = await capture(event());
    const corporate  = await capture(event(body));
    const adopted = checker.empty_registry(ADOPTER_ID, [SIGNER.id], TEXTS);
    const registry = controls();
    const audit = { receipt_id: individual.id, reason: "Synthetic evidence of a disputed assent",
        evidence_id: "synthetic:authority-review", evidence_sha256: checker.sha256("synthetic:authority-review"),
        verified_by: SIGNER.id, verified_at: "2026-12-10T12:01:00Z" };
    const pull = { number: 73, head: { sha: "a".repeat(40) } };
    const can_reuse = receipt => checker.evaluate_coverage(pull, [{ github_id: SIGNER.id }], adopted, [],
        { registry, receipts: [receipt] }).coverage_ok;
    assert.equal(can_reuse(individual), true);
    assert.equal(can_reuse(corporate), true);
    registry.online_signing.authority_endings.push({ ...audit, id: "authority-ending-1", github_id: null });
    checker.validate_registry(registry, SOURCE.repository_id, TEXTS);
    assert.equal(can_reuse(corporate), false);
    assert.equal(can_reuse(individual), true);
    registry.online_signing.invalid_receipts.push({ ...audit, id: "disputed-assent-1" });
    checker.validate_registry(registry, SOURCE.repository_id, TEXTS);
    assert.equal(can_reuse(individual), false);
});

test("only a human's affirmative creation event from the canonical repository can record form assent", async () => {
    for (const mutate of [input => { input.action = "edited"; },
        input => { input.sender.id = COLLEAGUE.id; },
        input => { input.issue.user.type = "Bot"; },
        input => { input.issue.pull_request = {}; }])
    {
        const input = event();
        mutate(input);
        await assert.rejects(capture(input), /authenticated contributor.*newly opened form/);
    }
    const different_owner = event(); different_owner.repository.owner.id = 31026;
    await assert.rejects(capture(different_owner), /canonical repository/);
    await assert.rejects(capture(event(), undefined, "another/repository"), /canonical repository/);

    for (const body of [acceptance("individual").replace("[x]", "[ ]"),
        acceptance("individual").replace("1.2", "1.1"),
        acceptance("individual") + " except for patent grants",
        "Please help me contribute"])
    {
        await assert.rejects(capture(event(body)), /agreement checkbox/);
    }
});

test("the actual collector archives the form once and reports submission errors without rewriting evidence", async () => {
    const route = `${API_ROOT}/contents/${FORM_PATH}`;
    const contents = object => ({ encoding: "base64", content: Buffer.from(JSON.stringify(object)).toString("base64") });
    const unavailable = Object.assign(new Error("Signed record archive temporarily unavailable"), { status: 503 });
    const absent = Object.assign(new Error("No saved receipt"), { status: 404 });
    let stored;
    let writing_blocked = true;
    const comments = [];
    const comments_route = `${API_ROOT}/issues/${NUMBER}/comments`;
    const api = { list: async endpoint => {
        assert.equal(endpoint, comments_route);
        return comments;
    }, request: async (method, endpoint, body) => {
        if (method === "GET" && endpoint === `${API_ROOT}/git/ref/heads/contribution-records`) {
            return { object: { sha: "records-sha" } };
        }
        if (method === "GET" && endpoint === `${API_ROOT}/contents/coverage.json?ref=records-sha`) {
            return contents(controls());
        }
        if (method === "GET" && endpoint === `${route}?ref=contribution-records`) {
            if (!stored) { throw absent; }
            return stored;
        }
        if (method === "PUT" && endpoint === route) {
            if (writing_blocked) { throw unavailable; }
            assert.equal(stored, undefined);
            assert.equal(body.branch, "contribution-records");
            stored = { encoding: "base64", content: body.content };
            return {};
        }
        if (method === "POST" && endpoint === comments_route) {
            comments.push({ user: { login: "github-actions[bot]", type: "Bot" }, body: body.body });
            return {};
        }
        if (method === "GET" && endpoint === "/users/unknown-author") {
            throw absent;
        }
        if (method === "GET" && endpoint === `${API_ROOT}/git/trees/records-sha?recursive=1`) {
            return { tree: [{ path: FORM_PATH, type: "blob", sha: "form-blob" }], truncated: false };
        }
        if (method === "GET" && endpoint === `${API_ROOT}/git/blobs/form-blob`) {
            return stored;
        }
        assert.fail(`Unexpected synthetic API request ${method} ${endpoint}`);
    } };
    const input = event();
    await assert.rejects(checker.ingest_form(api, SOURCE.repository, input, CONTEXT), /temporarily unavailable/);
    assert.equal(comments.length, 0);
    const corporate = `${acceptance("corporate")}\n\n### Legal entity\n\nBuild Systems Ltd\n\n### Signing role\n\nDirector`;
    const invalid = event(`${corporate}\n\n### Additional authors\n\n@unknown-author`);
    await assert.rejects(checker.ingest_form(api, SOURCE.repository, invalid, CONTEXT), /existing GitHub accounts/);
    await assert.rejects(checker.ingest_form(api, SOURCE.repository, invalid, CONTEXT), /existing GitHub accounts/);
    assert.equal(stored, undefined);
    assert.equal(comments.length, 1);
    assert.match(comments[0].body, /Use existing GitHub accounts.*Please submit a new signing form/);
    assert.doesNotMatch(comments[0].body, /unknown-author/);
    writing_blocked = false;
    await checker.ingest_form(api, SOURCE.repository, input, CONTEXT);
    await checker.ingest_form(api, SOURCE.repository, input, { ...CONTEXT, run_attempt: "2" });
    const receipts = await checker.read_receipts(api, SOURCE.repository, { sha: "records-sha", registry: controls() }, TEXTS);
    assert.equal(receipts.length, 1);
    assert.equal(receipts[0].assent_text, input.issue.body);
    assert.equal(receipts[0].event.run_attempt, "1");
});

test("the Surface workflow checks local PRs after saved assent independently of issue closure", () => {
    const workflow = fs.readFileSync(path.join(__dirname, "../../.github/workflows/contribution-signing.yml"), "utf8");
    assert.match(workflow, /  close-signing-form:\s+name: .*\s+needs: retain-form/);
    assert.match(workflow, /  contribution-coverage:\s+needs: retain-form/);
});
