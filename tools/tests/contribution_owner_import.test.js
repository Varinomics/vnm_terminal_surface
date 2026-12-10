"use strict";

const assert = require("node:assert/strict");
const test   = require("node:test");
const checker = require("../contribution_coverage.js");

const REPO = checker.SHARED_SCOPE.repository;
const REPO_ID = checker.SHARED_SCOPE.repository_id;
const OWNER_ID = checker.SHARED_SCOPE.owner_id;
const CUSTODIAN = { id: 31002, login: "synthetic-custodian", type: "User" };
const HEAD = "1".repeat(40);
const LICENCE = "2".repeat(40);
const RECORD = "THIRD_PARTY/contributions/example.md";
const WORKFLOW = `${REPO}/.github/workflows/contribution-coverage.yml@refs/heads/master`;
const CONTEXT = { event_name: "pull_request_target", run_id: "71001", run_attempt: "1", workflow_ref: WORKFLOW };
const REPOSITORY = { id: REPO_ID, owner: { id: OWNER_ID, login: "Varinomics" }, default_branch: "master" };
const PROVENANCE = "Origin URL and exact upstream revision:\n\n- Repository: https://github.com/Varinomics/synthetic_framework\n";
const registry = () => ({
    ...checker.empty_registry(REPO_ID, [CUSTODIAN.id], checker.agreement_texts()),
    shared_signing: { schema_version: 1, scope_id: checker.SHARED_SCOPE.id, role: "source",
        signing_pull_request: 69, adopters: [] }
});

function pull()
{
    return { id: 71003, number: 7, state: "open", user: { ...CUSTODIAN }, base: { repo: { id: REPO_ID } },
        head: { sha: HEAD }, body: `Material origin: imported-or-adapted\nProvenance records: ${RECORD}\n` };
}

function action()
{
    return { action: "labeled", repository: REPOSITORY, pull_request: pull(), sender: { ...CUSTODIAN },
        label: { name: checker.OWNER_IMPORT_LABEL, description: checker.OWNER_IMPORT_DESCRIPTION } };
}

function api(current = pull(), permission = "admin", provenance = PROVENANCE)
{
    let archived;
    const calls = [];
    const json = value => ({ encoding: "base64", content: Buffer.from(JSON.stringify(value)).toString("base64") });
    const missing = () => Object.assign(new Error("Missing synthetic path"), { status: 404 });
    return {
        calls,
        archived: () => archived,
        list: async route => {
            assert.equal(route, `/repos/${REPO}/pulls/7/reviews`);
            return [];
        },
        request: async (method, route, body) => {
            calls.push([method, route]);
            if (method === "PUT" && route === `/repos/${REPO}/contents/owner-import-reviews/v1/71001.json`) {
                assert.equal(body.branch, "contribution-records");
                archived = JSON.parse(Buffer.from(body.content, "base64").toString("utf8"));
                return {};
            }
            if (method === "DELETE" &&
                route === `/repos/${REPO}/issues/7/labels/${encodeURIComponent(checker.OWNER_IMPORT_LABEL)}`)
            {
                return [];
            }
            assert.equal(method, "GET");
            if (route === `/repos/${REPO}`) {
                return REPOSITORY;
            }
            if (route === `/repos/${REPO}/git/ref/heads/contribution-records`) {
                return { object: { sha: HEAD } };
            }
            if (route === `/repos/${REPO}/contents/coverage.json?ref=${HEAD}`) {
                return json(registry());
            }
            if (route === `/repos/${REPO}/collaborators/${CUSTODIAN.login}/permission`) {
                return { permission, user: CUSTODIAN };
            }
            if (route === `/repos/${REPO}/pulls/7`) {
                return current;
            }
            if (route === `/repos/${REPO}/contents/owner-import-reviews/v1/71001.json?ref=contribution-records`) {
                if (!archived) {
                    throw missing();
                }
                return json(archived);
            }
            if (route.startsWith(`/repos/${REPO}/contents/THIRD_PARTY/`)) {
                return { type: "file", encoding: "base64", content: Buffer.from(provenance).toString("base64") };
            }
            if (route === `/repos/${REPO}/contents/LICENSE?ref=${HEAD}`) {
                return { type: "file", sha: LICENCE };
            }
            throw new Error(`Unexpected synthetic API call ${route}`);
        }
    };
}

test("the custodian's single label authorizes the already disclosed import under the tracked destination licence", async () => {
    const mock = api();
    await checker.ingest_owner_import(mock, REPO, action(), CONTEXT);
    const saved = mock.archived();
    assert.equal(saved.id, "owner-import-71001");
    assert.equal(saved.github_id, CUSTODIAN.id);
    assert.equal(saved.head_sha, HEAD);
    assert.equal(saved.licence_blob_sha, LICENCE);
    assert.deepEqual(saved.provenance_paths, [RECORD]);
    assert.deepEqual(saved.source_repositories, ["Varinomics/synthetic_framework"]);
    assert.equal(saved.assent_text, checker.OWNER_IMPORT_DESCRIPTION);
    assert.ok(mock.calls.findIndex(([method]) => method === "PUT") <
        mock.calls.findIndex(([method]) => method === "DELETE"), "Archive before clearing the one-shot label.");
    assert.equal(await checker.review_material(mock, REPO, pull(), registry(), [saved]), true);
    assert.equal(checker.evaluate_coverage(pull(), [{ github_id: CUSTODIAN.id }], registry(), [saved]).coverage_ok,
        false, "An import decision cannot provide contributor agreement coverage.");
    await checker.ingest_owner_import(mock, REPO, action(), { ...CONTEXT, run_attempt: "2" });
    assert.equal(mock.calls.filter(([method]) => method === "PUT").length, 1);
});

test("owner import events reject ineligible accounts, substituted intent, stale heads and missing provenance", async () => {
    const capture = (event, mock = api(), context = CONTEXT) =>
        checker.capture_owner_import_review(mock, REPO, event, context, registry(), REPOSITORY);
    for (const change of [
        event => { event.sender.id += 1; },
        event => { event.sender.type = "Bot"; },
        event => { event.label.description = "Routine tracking only"; },
        event => { event.repository = { ...REPOSITORY, id: REPO_ID + 1 }; }
    ]) {
        const event = action();
        change(event);
        await assert.rejects(capture(event), /authorization label|records custodian/);
    }
    await assert.rejects(capture(action(), api(pull(), "write")), /administrator/);
    await assert.rejects(capture(action(), api(), { ...CONTEXT, event_name: "pull_request" }), /authorization label/);
    const changed = pull();
    changed.head.sha = "3".repeat(40);
    await assert.rejects(capture(action(), api(changed)), /pull request changed/i);
    const stale = api(changed);
    await assert.rejects(checker.ingest_owner_import(stale, REPO, action(), CONTEXT), /pull request changed/i);
    assert.equal(stale.archived(), undefined);
    assert.ok(stale.calls.some(([method]) => method === "DELETE"), "Release a rejected one-shot label for retry.");
    const incomplete = action();
    incomplete.pull_request.body = "Material origin: imported-or-adapted\nProvenance records: None\n";
    await assert.rejects(capture(incomplete, api(incomplete.pull_request)), /tracked provenance/);
});

test("foreign, ambiguous and hidden origin declarations use ordinary import review", async () => {
    assert.equal(await checker.offer_owner_import(api(), REPO, pull(), registry(), REPOSITORY), true);
    for (const provenance of [
        "- Repository: https://github.com/OtherOwner/foreign-source",
        PROVENANCE + "\n- Repository: https://github.com/OtherOwner/foreign-source",
        `\`\`\`markdown\n${PROVENANCE}\n\`\`\`\n`,
        "- Repository: https://github.com/Varinomics/.."
    ]) {
        const mock = api(pull(), "admin", provenance);
        assert.equal(await checker.offer_owner_import(mock, REPO, pull(), registry(), REPOSITORY), false);
        await assert.rejects(checker.capture_owner_import_review(mock, REPO, action(), CONTEXT, registry(), REPOSITORY),
            /disclosed sources in Varinomics repositories/);
    }
});

test("a later revision, changed provenance, removed authority or correction cannot reuse the owner decision", async () => {
    const mock = api();
    const saved = await checker.capture_owner_import_review(mock, REPO, action(), CONTEXT, registry(), REPOSITORY);
    const changed = pull();
    changed.head.sha = "3".repeat(40);
    assert.equal(await checker.review_material(mock, REPO, changed, registry(), [saved]), false);
    changed.head.sha = HEAD;
    changed.body = `Material origin: imported-or-adapted\nProvenance records: ${RECORD}, THIRD_PARTY/another.md\n`;
    assert.equal(await checker.review_material(mock, REPO, changed, registry(), [saved]), false);
    assert.equal(await checker.review_material(api(pull(), "write"), REPO, pull(), registry(), [saved]), false);
    const corrected = registry();
    corrected.online_signing.invalid_receipts.push({
        id: "synthetic-correction", evidence_id: "synthetic-evidence", evidence_sha256: checker.sha256("correction"),
        verified_by: CUSTODIAN.id, verified_at: "2026-12-10T00:00:00Z", receipt_id: saved.id,
        reason: "Synthetic evidence invalidated"
    });
    checker.validate_registry(corrected, REPO_ID, checker.agreement_texts());
    assert.equal(await checker.review_material(mock, REPO, pull(), corrected, [saved]), false);
});

test("only the owner's import prompt offers the one-click authorization", () => {
    const outcome = { coverage_ok: true, missing: [] };
    const owner_prompt = checker.signing_prompt(pull(), outcome, false, {}, true);
    assert.match(owner_prompt, /Labels → Authorize Varinomics import/);
    assert.doesNotMatch(owner_prompt, /have a maintainer/);
    assert.match(checker.signing_prompt(pull(), outcome, false, {}), /have a maintainer/);
    assert.doesNotMatch(checker.signing_prompt(pull(), outcome, true, {}, true), /Authorize Varinomics import/);
});
