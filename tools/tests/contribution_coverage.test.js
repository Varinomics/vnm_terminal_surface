"use strict";

const assert = require("node:assert/strict");
const fs     = require("node:fs");
const path   = require("node:path");
const test   = require("node:test");
const checker = require("../contribution_coverage.js");

// Synthetic events test the owner's contract; they are not executed contributor agreements.
const REPOSITORY = "synthetic/repository";
const REPOSITORY_ID = 31001;
const CUSTODIAN = 21010;
const AUTHOR_A  = 21001;
const AUTHOR_B  = 21002;
const TEXTS = checker.agreement_texts();
const CONTEXT = { event_name: "issue_comment", run_id: "71001", run_attempt: "1",
    workflow_ref: `${REPOSITORY}/.github/workflows/contribution-coverage.yml@refs/heads/master` };
const controls = () => checker.empty_registry(REPOSITORY_ID, [CUSTODIAN], TEXTS);

function pr(number = 7)
{
    return { number, state: "open", user: { id: AUTHOR_A, login: "author-a" },
        body: "Material origin: original\nAdditional authors: None\nProvenance records: None\n",
        head: { sha: number.toString(16).padStart(40, "0") }, commits: 1 };
}

function event(id = 51001, actor = AUTHOR_A, body = "/cla agree individual v1.1")
{
    return { action: "created", repository: { id: REPOSITORY_ID }, sender: { id: actor },
        issue: { number: 7, pull_request: { url: "https://api.github.com/repos/synthetic/repository/pulls/7" } },
        comment: { id, node_id: `synthetic-node-${id}`, body,
            user: { id: actor, login: actor === AUTHOR_A ? "author-a" : "author-b", type: "User" },
            created_at: "2026-11-06T12:00:00Z", updated_at: "2026-11-06T12:00:00Z",
            html_url: `https://github.com/${REPOSITORY}/pull/7#issuecomment-${id}` } };
}

function identity_api()
{
    return { request: async (method, route) => {
        assert.equal(method, "GET");
        if (route === "/users/author-b" || route === `/user/${AUTHOR_B}`) {
            return { id: AUTHOR_B, login: "author-b", type: "User" };
        }
        if (route.includes("/collaborators/")) { return { permission: "admin" }; }
        if (route.endsWith("/pulls/7"))       { return pr(); }
        throw new Error(`Unexpected synthetic API call ${route}`);
    } };
}

const receipt = (input = event(), registry = controls(), api = identity_api()) =>
    checker.capture_receipt(api, REPOSITORY, input, CONTEXT, registry, TEXTS);
const evaluate = (registry, receipts, actors = [{ github_id: AUTHOR_A, login: "author-a" }], pull = pr()) => {
    checker.validate_registry(registry, REPOSITORY_ID, TEXTS);
    return checker.evaluate_coverage(pull, actors, registry, receipts);
};
const evidence = id => ({ id, evidence_id: `synthetic:${id}`, evidence_sha256: checker.sha256(id),
    verified_by: CUSTODIAN, verified_at: "2026-11-06T12:01:00Z" });

test("personal assent retains authenticated creation and exact text/version, and covers same-project original submissions", async () => {
    const saved = await receipt();
    assert.equal(saved.github_id, AUTHOR_A);
    assert.equal(saved.created_at, event().comment.created_at);
    assert.equal(saved.comment_node_id, event().comment.node_id);
    assert.equal(saved.assent_text, "/cla agree individual v1.1");
    assert.equal(saved.agreement_identifier, "Varinomics-ICLA-1.1");
    assert.equal(checker.text_digest(saved.agreement_text), saved.agreement_sha256);
    assert.equal(evaluate(controls(), [saved]).coverage_ok, true);
    const earlier = pr(3); earlier.created_at = "2026-11-01T12:00:00Z";
    assert.equal(evaluate(controls(), [saved], [{ github_id: AUTHOR_A }], earlier).coverage_ok, true);
    assert.equal(evaluate(controls(), [saved], [{ github_id: AUTHOR_A }], pr(9)).coverage_ok, true);
});

test("edited/deleted events, impersonated senders and bots cannot create assent; retained grants survive comment changes", async () => {
    for (const mutate of [input => { input.action = "edited"; }, input => { input.action = "deleted"; },
        input => { input.sender.id = AUTHOR_B; }, input => { input.comment.user.type = "Bot"; }])
    {
        const input = event(); mutate(input);
        await assert.rejects(receipt(input), /newly created PR comment/);
    }
    const saved = await receipt();
    const later = event(); later.comment.body = "An edited comment cannot erase captured assent.";
    assert.equal(evaluate(controls(), [saved]).coverage_ok, true);
    assert.equal(saved.assent_text, "/cla agree individual v1.1");
});

test("one corporate assent covers signer/company and resolves authorised handles into stable IDs", async () => {
    const saved = await receipt(event(51001, AUTHOR_A,
        '/cla agree corporate v1.1 {"company":"Synthetic Example Ltd","role":"Director","authors":["@author-b"]}'));
    assert.deepEqual(saved.authorized_authors, [{ input: "@author-b", github_id: AUTHOR_B,
        login: "author-b", account_type: "User" }]);
    assert.equal(evaluate(controls(), [saved], [{ github_id: AUTHOR_A }, { github_id: AUTHOR_B }]).coverage_ok, true);
});

test("later online employee authorisation needs that representative's prior matching company assent", async () => {
    const company = await receipt(event(51001, AUTHOR_A,
        '/cla agree corporate v1.1 {"company":"Synthetic Example Ltd"}'));
    const auth = await receipt(event(51002, AUTHOR_A,
        '/cla authorize v1.1 {"company":"Synthetic Example Ltd","authors":["@author-b"]}'));
    assert.equal(evaluate(controls(), [auth], [{ github_id: AUTHOR_B }]).coverage_ok, false);
    assert.equal(evaluate(controls(), [company, auth], [{ github_id: AUTHOR_B }]).coverage_ok, true);
    company.created_at = "2026-11-06T12:01:00Z";
    assert.equal(evaluate(controls(), [company, auth], [{ github_id: AUTHOR_B }]).coverage_ok, false);
});

test("authority endings stop new automatic reliance, including pending heads, without erasing valid grants", async () => {
    const registry = controls();
    const company = await receipt(event(51001, AUTHOR_A,
        '/cla agree corporate v1.1 {"company":"Synthetic Ltd","authors":["@author-b"]}'));
    registry.online_signing.authority_endings.push({ ...evidence("ending-example"), receipt_id: company.id,
        github_id: AUTHOR_B, reason: "Synthetic removal of future automatic authorisation" });
    assert.equal(evaluate(registry, [company], [{ github_id: AUTHOR_B }], pr(3)).coverage_ok, false);
    assert.equal(evaluate(registry, [company], [{ github_id: AUTHOR_A }]).coverage_ok, true);
    registry.online_signing.authority_endings[0].github_id = null;
    assert.equal(evaluate(registry, [company]).coverage_ok, false);
    assert.equal(company.agreement_identifier, "Varinomics-CCLA-1.1");
    assert.equal(checker.text_digest(company.agreement_text), company.agreement_sha256);
});

test("all metadata and separately disclosed authors need actual coverage", async () => {
    const first = await receipt();
    const actors = [{ github_id: AUTHOR_A }, { github_id: AUTHOR_B }];
    assert.equal(evaluate(controls(), [first], actors).coverage_ok, false);
    const second = await receipt(event(51002, AUTHOR_B));
    assert.equal(evaluate(controls(), [first, second], actors).coverage_ok, true);
    const additional = await checker.additional_actors(identity_api(), "Additional authors: @author-b\n");
    assert.equal(evaluate(controls(), [first], [{ github_id: AUTHOR_A }, ...additional]).coverage_ok, false);
});

test("unlinked authors need verified identity mappings and disputed receipts remain retained but unusable", async () => {
    const registry = controls(); const saved = await receipt();
    assert.equal(evaluate(registry, [saved], [{ email: "unlinked@example.invalid" }]).coverage_ok, false);
    registry.online_signing.aliases.push({ ...evidence("alias-example"), github_id: AUTHOR_A, login: "author-a",
        email_sha256: checker.email_digest("unlinked@example.invalid"), withdrawn_at: null });
    assert.equal(evaluate(registry, [saved], [{ email: "unlinked@example.invalid" }]).coverage_ok, true);
    registry.online_signing.invalid_receipts.push({ ...evidence("correction-example"), receipt_id: saved.id,
        reason: "Synthetic disputed ownership evidence" });
    assert.equal(evaluate(registry, [saved]).coverage_ok, false);
    assert.equal(saved.assent_text, "/cla agree individual v1.1");
});

test("ordinary original work needs no per-PR administrative ledger; a CLA cannot approve an import", async () => {
    assert.equal(await checker.review_material({}, REPOSITORY, pr(), controls(), []), true);
    const pull = pr(); pull.body = "Material origin: imported-or-adapted\nProvenance records: THIRD_PARTY/example.toml\n";
    let approvals = [];
    const api = { request: async (method, route) => route.includes("/contents/")
        ? { type: "file" } : { permission: "write" }, list: async () => approvals };
    const saved = await receipt();
    assert.equal(await checker.review_material(api, REPOSITORY, pull, controls(), [saved]), false);
    approvals = [{ state: "APPROVED", commit_id: pull.head.sha, user: { id: AUTHOR_B, login: "author-b" } }];
    assert.equal(await checker.review_material(api, REPOSITORY, pull, controls(), [saved]), true);
    approvals[0].commit_id = pr(8).head.sha;
    assert.equal(await checker.review_material(api, REPOSITORY, pull, controls(), [saved]), false);
});

test("the PR template requires an unambiguous material-origin selection and preserves import review", async () => {
    const template = fs.readFileSync(path.resolve(__dirname, "../../.github/pull_request_template.md"), "utf8");
    const original = template.replace("- [ ] Original changes only", "- [X] Original changes only");
    const imported = template.replace("- [ ] Includes imported or adapted material", "- [x] Includes imported or adapted material");
    const pull = pr();
    const approved = { state: "APPROVED", commit_id: pull.head.sha,
        user: { id: AUTHOR_B, login: "author-b" } };
    const api = { request: async (method, route) => route.includes("/contents/")
        ? { type: "file" } : { permission: "write" }, list: async () => [approved] };
    const review = async body => checker.review_material(api, REPOSITORY, { ...pull, body }, controls(), []);

    assert.equal(await review(template), false);
    assert.equal(await review(original), true);
    assert.equal(await review(original.replace("- [ ] Includes", "- [x] Includes")), false);
    assert.equal(await review(`${original}\nMaterial origin: imported-or-adapted\n`), false);
    assert.equal(await review(original.replace("## Material origin", "## Example")), false);
    const example = ["````markdown", original, "```", "Material origin: original", "````"].join("\n");
    assert.equal(await review(example), false);
    assert.equal(await review(`<!--\n${original}\n-->`), false);
    assert.equal(await review("Document the `<!--` marker.\n\n" + original), true);
    assert.equal(await review(`${original}\n\n${example}\n\n> Material origin: imported-or-adapted\n`), true);
    assert.equal(await review(imported), false);
    const with_provenance = imported.replace("Provenance records: None", "Provenance records: THIRD_PARTY/example.toml");
    assert.equal(await review(with_provenance), true);
    assert.equal(await review(with_provenance.replace("THIRD_PARTY/", "../")), false);

    api.request = async () => { throw Object.assign(new Error("Missing provenance file"), { status: 404 }); };
    assert.equal(await review(with_provenance), false);
    api.request = async () => { throw Object.assign(new Error("GitHub unavailable"), { status: 503 }); };
    await assert.rejects(review(with_provenance), /GitHub unavailable/);
});

test("a sole maintainer's genuine current-head import-review comment is viable; another author cannot approve it", async () => {
    const pull = pr();
    const review = await receipt(event(51003, AUTHOR_A, `/cla review imports ${pull.head.sha}`));
    pull.body = "Material origin: imported-or-adapted\nProvenance records: THIRD_PARTY/example.toml\n";
    const api = { request: async (method, route) => route.includes("/contents/")
        ? { type: "file" } : { permission: "admin" }, list: async () => [] };
    assert.equal(await checker.review_material(api, REPOSITORY, pull, controls(), [review]), true);
    pull.head.sha = pr(8).head.sha;
    assert.equal(await checker.review_material(api, REPOSITORY, pull, controls(), [review]), false);
    await assert.rejects(receipt(event(51004, AUTHOR_B, `/cla review imports ${pr().head.sha}`), controls(),
        { request: async () => ({ permission: "read" }) }), /repository maintainer/);
});

test("qualified/malformed commands and bot-wide authorisations cannot create grants", async () => {
    assert.throws(() => checker.parse_command('/cla agree corporate v1.1 {"company":"Synthetic Ltd","exception":"No patents"}'), /only company/);
    assert.throws(() => checker.parse_command("/cla agree individual v1.1 except patents"), /Use \/cla agree/);
    await assert.rejects(receipt(event(51001, AUTHOR_A,
        '/cla agree corporate v1.1 {"company":"Synthetic Ltd","authors":[21002]}'), controls(),
        { request: async () => ({ id: AUTHOR_B, login: "synthetic-bot", type: "Bot" }) }), /specific reviewed/);
});

function receipt_store(conflict = false)
{
    const files = new Map();
    const api = { request: async (method, route, body) => {
        const key = route.split("?")[0];
        if (method === "GET") {
            if (files.has(key)) { return { encoding: "base64", content: files.get(key) }; }
            const error = new Error("Synthetic missing receipt"); error.status = 404; throw error;
        }
        assert.equal(method, "PUT"); assert.equal(body.branch, "contribution-records");
        assert.match(key, /\/assents\/v1\.[12]\/\d+\.json$/);
        if (conflict && key.endsWith("51002.json")) {
            conflict = false; const error = new Error("Synthetic concurrent write"); error.status = 409; throw error;
        }
        files.set(key, body.content); return {};
    } };
    return { api, files };
}

test("concurrent authors are archived independently with conflict retry, and a replay cannot rewrite assent", async () => {
    const first = await receipt(); const second = await receipt(event(51002, AUTHOR_B));
    const { api, files } = receipt_store(true);
    await Promise.all([checker.append_receipt(api, REPOSITORY, first), checker.append_receipt(api, REPOSITORY, second)]);
    assert.equal(files.size, 2);
    const saved = [...files.values()].map(value => JSON.parse(Buffer.from(value, "base64").toString("utf8")));
    assert.equal(evaluate(controls(), saved, [{ github_id: AUTHOR_A }, { github_id: AUTHOR_B }]).coverage_ok, true);
    assert.equal(await checker.append_receipt(api, REPOSITORY, first), false);
    await assert.rejects(checker.append_receipt(api, REPOSITORY, { ...first, assent_text: "Changed" }), /cannot be rewritten/);
    const altered = { ...first, agreement_text: first.agreement_text + "Changed" };
    assert.throws(() => checker.validate_receipt(altered, controls(), TEXTS), /exact agreement version/);
});

test("an archive failure cannot produce a retained grant", async () => {
    const saved = await receipt();
    const api = { request: async method => {
        const error = new Error("Synthetic archive outage"); error.status = method === "GET" ? 404 : 500; throw error;
    } };
    await assert.rejects(checker.append_receipt(api, REPOSITORY, saved), /archive outage/);
    assert.equal(evaluate(controls(), []).coverage_ok, false);
});

const connection = (nodes, next = null, total = nodes.length) =>
    ({ nodes, totalCount: total, pageInfo: { hasNextPage: next !== null, endCursor: next } });
const actor = id => ({ email: `author-${id}@example.invalid`, name: "Synthetic Author",
    user: { databaseId: id, login: id === AUTHOR_A ? "author-a" : "author-b" } });
const commit = (oid, authors, message = "Synthetic contribution") =>
    ({ commit: { oid, message, author: { email: authors.nodes[0].email }, authors } });

test("complete-author enumeration follows all commit and co-author pages beyond the REST 250-commit cap", async () => {
    const pull = pr(); pull.commits = 251;
    const api = { graphql: async (query, variables) => {
        if (query.includes("$oid:")) { return { repository: { object: { authors: connection([actor(AUTHOR_B)], null, 2) } } }; }
        const offset = variables.after === null ? 0 : Number(variables.after);
        const count = Math.min(100, 251 - offset);
        const nodes = Array.from({ length: count }, (_, index) => commit(
            (offset + index + 1).toString(16).padStart(40, "0"),
            connection([actor(AUTHOR_A)], offset + index === 250 ? "author-next" : null, offset + index === 250 ? 2 : 1)));
        return { repository: { pullRequest: { headRefOid: pull.head.sha,
            commits: connection(nodes, offset + count < 251 ? String(offset + count) : null, 251) } } };
    } };
    const authors = await checker.collect_actors(api, REPOSITORY, pull);
    assert.equal(authors.length, 253); assert.equal(authors.at(-1).github_id, AUTHOR_B);
});

function repository_api(pulls, registry, receipts)
{
    const statuses = new Map();
    const encode = data => ({ encoding: "base64", content: Buffer.from(JSON.stringify(data)).toString("base64") });
    const api = {
        list: async route => route.endsWith("pulls?state=open") ? pulls : [],
        graphql: async (query, variables) => ({ repository: { pullRequest: {
            headRefOid: pulls.find(item => item.number === variables.number).head.sha,
            commits: connection([commit("a", connection([actor(AUTHOR_A)]))]) } } }),
        request: async (method, route, body) => {
            if (route === `/repos/${REPOSITORY}`) { return { id: REPOSITORY_ID, default_branch: "master" }; }
            if (route.includes("/git/ref/heads/")) { return { object: { sha: "snapshot" } }; }
            if (route.includes("/contents/coverage.json")) { return { ...encode(registry), sha: "controls" }; }
            if (route.includes("/git/trees/")) { return { truncated: false, tree: receipts.map((item, index) =>
                ({ type: "blob", path: `assents/v1.1/${item.comment_id}.json`, sha: String(index) })) }; }
            if (route.includes("/git/blobs/")) { return encode(receipts[Number(route.split("/").at(-1))]); }
            if (route.includes("/statuses/")) { statuses.set(`${route.split("/").at(-1)}:${body.context}`, body.state); return {}; }
            if (route.includes("/pulls/")) { return structuredClone(pulls.find(item => route.endsWith(`/pulls/${item.number}`))); }
            if (method === "POST" && route.endsWith("/comments")) { return {}; }
            const error = new Error("Synthetic invalid additional author or provenance path"); error.status = 404; throw error;
        }
    };
    return { api, statuses };
}

test("a PR-local unknown author cannot poison an unrelated covered PR's head", async () => {
    const good = pr(); const bad = pr(8);
    bad.body = bad.body.replace("Additional authors: None", "Additional authors: @does-not-exist");
    const { api, statuses } = repository_api([bad, good], controls(), [await receipt()]);
    assert.equal(await checker.check_repository(api, REPOSITORY, null, "https://example.invalid/run"), false);
    assert.equal(statuses.get(`${good.head.sha}:${checker.status_contexts(0)[0]}`), "success");
    assert.equal(statuses.get(`${good.head.sha}:${checker.status_contexts(0)[1]}`), "success");
    assert.equal(statuses.get(`${bad.head.sha}:${checker.status_contexts(0)[0]}`), "failure");
});

test("the fork-review relay has no permissions or checkout and feeds a trusted-default API-only check", () => {
    const root = path.resolve(__dirname, "../..");
    const relay = fs.readFileSync(path.join(root, ".github/workflows/contribution-review-relay.yml"), "utf8");
    const caller = fs.readFileSync(path.join(root, ".github/workflows/contribution-coverage.yml"), "utf8");
    const shared = fs.readFileSync(path.join(root, ".github/workflows/check-contributions.yml"), "utf8");
    assert.match(relay, /pull_request_review:/); assert.match(relay, /permissions: \{\}/);
    assert.match(relay, /run: 'true'/); assert.doesNotMatch(relay, /uses:|checkout/);
    assert.match(caller, /workflow_run:\n    workflows: \[Contribution review relay\]/);
    assert.match(caller, /github.event.workflow_run.event == 'pull_request_review'/);
    assert.match(shared, /ref: master/); assert.match(shared, /retain-assent:/);
    assert.match(shared, /check:\n[\s\S]*concurrency:/);
    assert.doesNotMatch(caller, /concurrency:/);
});

test("empty registry migration preserves frozen versions and refuses to discard executed agreements", () => {
    const previous = { schema_version: 1, repository_id: REPOSITORY_ID, generation: 0, custodians: [CUSTODIAN],
        agreements: controls().agreements.filter(item => item.id.endsWith("v1.0")),
        individuals: [], corporations: [], corporate_authorizations: [], exceptions: [], material_reviews: [] };
    const next = checker.upgrade_empty_registry(previous, TEXTS);
    assert.equal(next.generation, 0); assert.equal(next.online_signing.schema_version, 1);
    assert.doesNotThrow(() => checker.require_retained_records(previous, next));
    previous.individuals.push({ id: "synthetic-executed-agreement" });
    assert.throws(() => checker.upgrade_empty_registry(previous, TEXTS), /no executed signing evidence/);
});

test("an old in-flight green cannot satisfy a corrected records generation, and interrupted publication retries safely", async () => {
    const registry = controls(); const pull = pr(); const saved = await receipt();
    const { api, statuses } = repository_api([pull], registry, [saved]);
    let ruleset = { name: "Contribution rights", target: "branch", enforcement: "active", bypass_actors: [],
        conditions: { ref_name: { include: ["~DEFAULT_BRANCH"], exclude: [] } },
        rules: [ { type: "non_fast_forward" }, { type: "required_status_checks", parameters: {
            required_status_checks: [
                ...checker.status_contexts(0).map(context => ({ context, integration_id: 15368 })),
                { context: "unrelated-check", integration_id: 18001 }
            ] } } ] };
    let control_reads = 0; let rule_writes = 0;
    const original_request = api.request;
    api.request = async (method, route, body) => {
        if (route.endsWith("/rulesets/9001")) {
            if (method === "PUT") { ruleset = structuredClone(body); rule_writes += 1; }
            return structuredClone(ruleset);
        }
        const answer = await original_request(method, route, body);
        if (route.includes("/contents/coverage.json") && ++control_reads === 2) {
            // The old checker has its last snapshot. Admin advances the merge contract before changing proof.
            await checker.advance_required_generation(api, REPOSITORY, 9001, 0, "master");
            registry.generation = 1;
        }
        return answer;
    };
    assert.equal(await checker.check_repository(api, REPOSITORY, null, "https://example.invalid/run"), true);
    assert.equal(statuses.get(`${pull.head.sha}:${checker.status_contexts(0)[0]}`), "success");
    const required = ruleset.rules[1].parameters.required_status_checks;
    assert.deepEqual(required.slice(0, 2).map(item => item.context), checker.status_contexts(1));
    assert.equal(required.slice(0, 2).every(item => statuses.get(`${pull.head.sha}:${item.context}`) === "success"), false);
    assert.equal(required[2].context, "unrelated-check");
    assert.deepEqual(ruleset.rules[0], { type: "non_fast_forward" });
    await checker.advance_required_generation(api, REPOSITORY, 9001, 0, "master");
    assert.equal(rule_writes, 1);
});

test("generation publication accepts only the explicit owner bypass and preserves it unchanged", async () => {
    const owner = { actor_id: 20025756, actor_type: "User", bypass_mode: "always" };
    for (const actors of [[], [owner],
        [{ ...owner, actor_id: AUTHOR_B }],
        [{ ...owner, actor_type: "Team" }],
        [{ ...owner, actor_type: "RepositoryRole" }],
        [{ ...owner, actor_type: "Integration" }],
        [{ ...owner, bypass_mode: "pull_request" }],
        [owner, { actor_id: AUTHOR_B, actor_type: "User", bypass_mode: "always" }]])
    {
        const ruleset = { name: "Contribution rights", target: "branch", enforcement: "active",
            bypass_actors: actors,
            conditions: { ref_name: { include: ["~DEFAULT_BRANCH"], exclude: [] } },
            rules: [{ type: "required_status_checks", parameters: { required_status_checks:
                checker.status_contexts(1).map(context => ({ context, integration_id: 15368 })) } }] };
        let written;
        const api = { request: async (method, route, body) => {
            assert.equal(route, `/repos/${REPOSITORY}/rulesets/9001`);
            if (method === "PUT") { written = structuredClone(body); }
            return structuredClone(ruleset);
        } };
        const publication = checker.advance_required_generation(api, REPOSITORY, 9001, 1, "master");
        if (actors.length === 0 || actors.length === 1 && actors[0] === owner) {
            await publication;
            assert.equal(JSON.stringify(written.bypass_actors), JSON.stringify(actors));
            assert.deepEqual(written.rules[0].parameters.required_status_checks.map(item => item.context),
                checker.status_contexts(2));
        }
        else {
            await assert.rejects(publication, /only the recorded owner's direct-push bypass/);
            assert.equal(written, undefined);
        }
    }
});

const SHARED_REPOSITORY = checker.SHARED_SCOPE.repository;
const SHARED_CONSUMER   = "Varinomics/synthetic_consumer";
const OTHER_CONSUMER    = "Varinomics/synthetic_other";
const SHARED_RULESET = 92001;
const CONSUMER_RULESET = 92002;
const CONSUMER_SHARED_RULESET = 93002;

function shared_controls()
{
    const registry = checker.empty_registry(checker.SHARED_SCOPE.repository_id, [CUSTODIAN], TEXTS);
    registry.shared_signing = { schema_version: 1, scope_id: checker.SHARED_SCOPE.id,
        role: "source", signing_pull_request: 11,
        adopters: [{ repository: SHARED_CONSUMER, repository_id: REPOSITORY_ID,
            ruleset_id: CONSUMER_RULESET, shared_ruleset_id: CONSUMER_SHARED_RULESET }] };
    return registry;
}

function adopting_controls(repository_id = REPOSITORY_ID)
{
    const registry = checker.empty_registry(repository_id, [CUSTODIAN], TEXTS);
    registry.shared_signing = { schema_version: 1, scope_id: checker.SHARED_SCOPE.id,
        role: "adopter", source_repository_id: checker.SHARED_SCOPE.repository_id };
    return registry;
}

async function shared_receipt(body = "/cla agree individual v1.2", id = 61001)
{
    const input = event(id, AUTHOR_A, body);
    input.repository = { id: checker.SHARED_SCOPE.repository_id, owner: { id: checker.SHARED_SCOPE.owner_id } };
    input.comment.html_url = `https://github.com/${SHARED_REPOSITORY}/pull/7#issuecomment-${id}`;
    return checker.capture_receipt(identity_api(), SHARED_REPOSITORY, input,
        { ...CONTEXT, workflow_ref: `${SHARED_REPOSITORY}/.github/workflows/contribution-coverage.yml@refs/heads/master` },
        shared_controls(), TEXTS);
}

test("one express shared assent covers a stable account across adopting projects without changing old agreements", async () => {
    const saved = await shared_receipt();
    const shared = { registry: shared_controls(), receipts: [saved] };
    for (const repository_id of [REPOSITORY_ID, 31002]) {
        assert.equal(checker.evaluate_coverage(pr(), [{ github_id: AUTHOR_A, login: "renamed-author" }],
            adopting_controls(repository_id), [], shared).coverage_ok, true);
    }
    assert.equal(checker.evaluate_coverage(pr(), [{ github_id: AUTHOR_B, login: "author-a" }],
        adopting_controls(), [], shared).coverage_ok, false);
    assert.equal(saved.scope.id, checker.SHARED_SCOPE.id);
    assert.equal(saved.repository_id, checker.SHARED_SCOPE.repository_id);
    assert.equal(saved.agreement_identifier, "Varinomics-ICLA-1.2");
    assert.equal(checker.text_digest(TEXTS["individual-v1.1"]),
        "a99c54e7def4103e64f74175eda9a6789e0925265f2caa2e0d96da9b4e3a039f");
    assert.equal(checker.text_digest(TEXTS["corporate-v1.1"]),
        "582711d7d554f6adaad9e97f859979e5354effdc137ebc4a3b190be84b4f2699");
});

test("repository-specific receipt is not upgraded or shared, and owner/custodian status creates no grant", async () => {
    const old = await shared_receipt("/cla agree individual v1.1");
    const shared = { registry: shared_controls(), receipts: [old] };
    assert.equal(checker.evaluate_coverage(pr(), [{ github_id: AUTHOR_A }], adopting_controls(), [], shared).coverage_ok, false);
    assert.equal(checker.evaluate_coverage(pr(), [{ github_id: CUSTODIAN }], adopting_controls(), [], shared).coverage_ok, false);
    assert.throws(() => checker.validate_receipt({ ...old, scope: { id: checker.SHARED_SCOPE.id } },
        shared_controls(), TEXTS), /cannot acquire cross-project scope/);
    const newer = await shared_receipt();
    await assert.rejects(receipt(event(61002, AUTHOR_A, "/cla agree individual v1.2")), /cross-project agreement.*signing link/);
    assert.throws(() => checker.validate_receipt({ ...newer, repository_id: REPOSITORY_ID },
        adopting_controls(), TEXTS), /canonical source identity/);
});

test("shared corporate authorisations require matching shared acceptance and obey source endings and corrections", async () => {
    const old = await shared_receipt('/cla agree corporate v1.1 {"company":"Synthetic Example Ltd"}');
    const auth = await shared_receipt('/cla authorize v1.2 {"company":"Synthetic Example Ltd","authors":["@author-b"]}', 61002);
    const shared = { registry: shared_controls(), receipts: [old, auth] };
    const covered = () => checker.evaluate_coverage(pr(3), [{ github_id: AUTHOR_B }], adopting_controls(), [], shared).coverage_ok;
    assert.equal(covered(), false);
    const company = await shared_receipt('/cla agree corporate v1.2 {"company":"Synthetic Example Ltd"}', 61003);
    shared.receipts.push(company);
    assert.equal(covered(), true);
    shared.registry.online_signing.authority_endings.push({ ...evidence("shared-ending"), receipt_id: company.id,
        github_id: AUTHOR_B, reason: "Synthetic end of automatic corporate reliance" });
    assert.equal(covered(), false);
    shared.registry.online_signing.authority_endings = [];
    shared.registry.online_signing.invalid_receipts.push({ ...evidence("shared-dispute"), receipt_id: auth.id,
        reason: "Synthetic disputed authorisation" });
    assert.equal(covered(), false);
    assert.equal(company.assent_text, '/cla agree corporate v1.2 {"company":"Synthetic Example Ltd"}');
});

function shared_repository_api(source_receipts = [])
{
    const source = shared_controls();
    const registries = new Map([[SHARED_REPOSITORY, source], [SHARED_CONSUMER, adopting_controls()]]);
    const receipts = new Map([[SHARED_REPOSITORY, source_receipts], [SHARED_CONSUMER, []]]);
    const rulesets = new Map();
    const statuses = new Map();
    const history = [];
    const calls = [];
    const encode = value => ({ encoding: "base64", content: Buffer.from(JSON.stringify(value)).toString("base64") });
    const rule = (generation, shared) => ({ name: "Synthetic contribution gate", target: "branch", enforcement: "active",
        bypass_actors: [], conditions: { ref_name: { include: ["~DEFAULT_BRANCH"], exclude: [] } },
        rules: [{ type: "required_status_checks", parameters: { required_status_checks: [
            ...checker.status_contexts(generation).map(context => ({ context, integration_id: 15368 })),
            ...(shared ? [{ context: checker.shared_status_context(0), integration_id: 15368 }] : []),
            { context: "unrelated-check", integration_id: 18001 }
        ] } }] });
    rulesets.set(`${SHARED_REPOSITORY}/${SHARED_RULESET}`, rule(0, false));
    rulesets.set(`${SHARED_CONSUMER}/${CONSUMER_RULESET}`, rule(0, false));
    const shared_rule = rule(0, false);
    shared_rule.rules[0].parameters.required_status_checks =
        [{ context: checker.shared_status_context(0), integration_id: 15368 }];
    rulesets.set(`${SHARED_CONSUMER}/${CONSUMER_SHARED_RULESET}`, shared_rule);
    const api = {
        list: async route => route.endsWith("pulls?state=open") ? [pr()] : [],
        graphql: async () => ({ repository: { pullRequest: { headRefOid: pr().head.sha,
            commits: connection([commit("synthetic-commit", connection([actor(AUTHOR_A)]))]) } } }),
        request: async (method, route, body) => {
            calls.push({ method, route, body: structuredClone(body) });
            const match = /^\/repos\/([^/]+\/[^/]+)(.*)$/.exec(route);
            assert.ok(match, `Unexpected synthetic route ${route}`);
            const [, repository, suffix] = match;
            const registry = registries.get(repository);
            assert.ok(registry, `Unexpected synthetic repository ${repository}`);
            if (!suffix) {
                return { id: registry.repository_id, owner: { id: checker.SHARED_SCOPE.owner_id }, default_branch: "master" };
            }
            if (suffix.startsWith("/rulesets/")) {
                const key = `${repository}/${suffix.split("/").at(-1)}`;
                assert.ok(rulesets.has(key));
                if (method === "PUT") { rulesets.set(key, structuredClone(body)); }
                return structuredClone(rulesets.get(key));
            }
            if (suffix.startsWith("/git/ref/heads/")) {
                const sha = checker.sha256(JSON.stringify([registry.generation, receipts.get(repository)])).slice(0, 40);
                return { object: { sha } };
            }
            if (suffix.startsWith("/contents/coverage.json")) {
                if (method === "PUT") {
                    assert.equal(body.sha, `control-${registry.generation}`);
                    registries.set(repository, JSON.parse(Buffer.from(body.content, "base64")));
                    return {};
                }
                return { ...encode(registry), sha: `control-${registry.generation}` };
            }
            if (suffix.startsWith("/git/trees/")) {
                return { truncated: false, tree: (receipts.get(repository) || []).map((saved, index) =>
                    ({ type: "blob", path: `assents/${saved.agreement_id?.endsWith("v1.2") ? "v1.2" : "v1.1"}/${saved.comment_id}.json`,
                        sha: String(index) })) };
            }
            if (suffix.startsWith("/git/blobs/")) { return encode(receipts.get(repository)[Number(suffix.split("/").at(-1))]); }
            if (suffix === `/commits/${pr().head.sha}/statuses?per_page=100`) { return history; }
            if (suffix.startsWith("/statuses/")) {
                statuses.set(`${repository}:${body.context}`, body.state);
                history.unshift({ ...body, creator: { id: 41898282 } });
                return {};
            }
            if (suffix.startsWith("/pulls/")) { return pr(); }
            if (method === "POST" && suffix.endsWith("/comments")) { return {}; }
            throw new Error(`Unexpected synthetic API call ${method} ${route}`);
        }
    };
    return { api, registries, rulesets, statuses, calls, rule, receipts, history };
}

test("actual checker reads the canonical source and posts distinct shared coverage while preserving local material review", async () => {
    const fixture = shared_repository_api([await shared_receipt()]);
    assert.equal(await checker.check_repository(fixture.api, SHARED_CONSUMER, null, "https://example.invalid/run"), true);
    assert.equal(fixture.calls.some(call => call.method === "POST" && call.route.endsWith("/comments")), false);
    for (const context of [...checker.status_contexts(0), checker.shared_status_context(0)]) {
        assert.equal(fixture.statuses.get(`${SHARED_CONSUMER}:${context}`), "success");
    }
    assert.equal(fixture.calls.some(call => call.method !== "GET" && call.route.startsWith(`/repos/${SHARED_REPOSITORY}/`)), false);
    const pull = pr();
    pull.body = "Material origin: imported-or-adapted\nProvenance records: THIRD_PARTY/synthetic.md\n";
    const material_api = { request: async () => ({ type: "file" }), list: async () => [] };
    assert.equal(await checker.review_material(material_api, SHARED_CONSUMER, pull,
        adopting_controls(), [await shared_receipt()]), false);
});

test("a shared receipt clears the signing request while a disclosed import still needs review", async () => {
    const fixture = shared_repository_api([await shared_receipt()]);
    const pull = pr();
    pull.body = "Material origin: imported-or-adapted\nProvenance records: THIRD_PARTY/synthetic.md\n";
    const request = fixture.api.request;
    const list = fixture.api.list;
    let updated = null;
    fixture.api.request = async (method, route, body) => {
        if (route.endsWith(`/pulls/${pull.number}`)) { return pull; }
        if (route.includes("/contents/THIRD_PARTY/")) { return { type: "file" }; }
        if (method === "PATCH" && route.endsWith("/issues/comments/61005")) {
            updated = body.body;
            return {};
        }
        return request(method, route, body);
    };
    fixture.api.list = async route => route.endsWith(`/issues/${pull.number}/comments`) ? [{
        id: 61005, user: { login: "github-actions[bot]", type: "Bot" },
        body: "<!-- varinomics-contribution-check -->\nPlease sign the CLA."
    }] : list(route);

    assert.equal(await checker.check_repository(fixture.api, SHARED_CONSUMER, null, "https://example.invalid/run"), false);
    assert.match(updated, /maintainer verify the provenance and licence obligations/);
    assert.doesNotMatch(updated, /sign the CLA|issues\/new\?template=/);
});

test("an unavailable owner-label offer preserves independently verified CLA coverage", async () => {
    const fixture = shared_repository_api([await shared_receipt()]);
    fixture.registries.get(SHARED_CONSUMER).custodians.push(AUTHOR_A);
    const pull = pr();
    pull.user.type = "User";
    pull.body = "Material origin: imported-or-adapted\nProvenance records: THIRD_PARTY/synthetic.md\n";
    const request = fixture.api.request;
    let prompt;
    let offer_attempted = false;
    fixture.api.request = async (method, route, body) => {
        if (route.endsWith(`/pulls/${pull.number}`)) { return pull; }
        if (route.includes("/contents/THIRD_PARTY/")) { return { type: "file" }; }
        if (route.endsWith("/collaborators/author-a/permission")) {
            offer_attempted = true;
            throw new Error("Synthetic GitHub collaborator lookup outage");
        }
        if (method === "POST" && route.endsWith("/comments")) {
            prompt = body.body;
        }
        return request(method, route, body);
    };
    assert.equal(await checker.check_repository(fixture.api, SHARED_CONSUMER, null, "https://example.invalid/run"), false);
    assert.equal(offer_attempted, true);
    assert.equal(fixture.statuses.get(`${SHARED_CONSUMER}:${checker.status_contexts(0)[0]}`), "success");
    assert.equal(fixture.statuses.get(`${SHARED_CONSUMER}:${checker.shared_status_context(0)}`), "success");
    assert.equal(fixture.statuses.get(`${SHARED_CONSUMER}:${checker.status_contexts(0)[1]}`), "failure");
    assert.match(prompt, /maintainer verify the provenance and licence obligations/);
});

test("scheduled refresh reuses new shared assent once and preserves outstanding material review", async () => {
    const fixture = shared_repository_api();
    const context = checker.shared_status_context(0);
    const material_context = checker.status_contexts(0)[1];
    const pull = pr();
    pull.body = "Material origin: imported-or-adapted\nProvenance records: THIRD_PARTY/provenance.md\n";
    const request = fixture.api.request;
    fixture.api.request = async (method, route, body) => {
        if (route === `/repos/${SHARED_CONSUMER}/pulls/${pull.number}`) { return pull; }
        if (route.includes("/contents/THIRD_PARTY/provenance.md")) { return { type: "file" }; }
        return request(method, route, body);
    };
    const run = refresh => checker.check_repository(fixture.api, SHARED_CONSUMER, null,
        "https://example.invalid/run", refresh);
    assert.equal(await run(false), false);
    assert.equal(fixture.statuses.get(`${SHARED_CONSUMER}:${context}`), "failure");
    const initial_status_count = fixture.history.length;
    fixture.calls.length = 0;
    assert.equal(await run(true), true);
    assert.equal(fixture.history.length, initial_status_count);
    assert.equal(fixture.calls.some(call => call.route.includes("/git/trees/")), false);

    fixture.receipts.get(SHARED_REPOSITORY).push(await shared_receipt());
    assert.equal(await run(true), true);
    assert.equal(fixture.statuses.get(`${SHARED_CONSUMER}:${context}`), "success");
    assert.equal(fixture.statuses.get(`${SHARED_CONSUMER}:${material_context}`), "failure");
    assert.equal(fixture.history.length, initial_status_count + 2);
    assert.equal(await run(true), true);
    assert.equal(fixture.history.length, initial_status_count + 2);
});

test("scheduled refresh trusts Actions history and retries incomplete evidence without duplicate statuses", async () => {
    const fixture = shared_repository_api([await shared_receipt()]);
    const context = checker.shared_status_context(0);
    fixture.history.push({ context, state: "success", creator: { id: AUTHOR_A } });
    const graphql = fixture.api.graphql;
    fixture.api.graphql = async () => { throw new Error("Synthetic GitHub metadata outage"); };
    const run = () => checker.check_repository(fixture.api, SHARED_CONSUMER, null, "https://example.invalid/run", true);
    assert.equal(await run(), false);
    assert.equal(fixture.statuses.get(`${SHARED_CONSUMER}:${context}`), undefined);
    assert.equal(await run(), false);
    assert.equal(fixture.history.length, 1);

    fixture.api.graphql = graphql;
    assert.equal(await run(), true);
    assert.equal(fixture.statuses.get(`${SHARED_CONSUMER}:${context}`), "success");
});

test("scheduled refresh retries unreadable material evidence without publishing partial results", async () => {
    const fixture = shared_repository_api();
    const pull = pr();
    pull.body = "Material origin: imported-or-adapted\nProvenance records: THIRD_PARTY/provenance.md\n";
    const request = fixture.api.request;
    fixture.api.request = async (method, route, body) => {
        if (route === `/repos/${SHARED_CONSUMER}/pulls/${pull.number}`) { return pull; }
        if (route.includes("/contents/THIRD_PARTY/provenance.md")) { return { type: "file" }; }
        if (route.includes("/collaborators/maintainer/permission")) { return { permission: "maintain" }; }
        return request(method, route, body);
    };
    const list = fixture.api.list;
    let reviews_available = true;
    fixture.api.list = async route => {
        if (!route.endsWith("/reviews")) { return list(route); }
        if (!reviews_available) { throw new Error("Synthetic GitHub review metadata outage"); }
        return [{ state: "APPROVED", commit_id: pull.head.sha, user: { id: CUSTODIAN, login: "maintainer" } }];
    };
    const coverage_context = checker.shared_status_context(0);
    const material_context = checker.status_contexts(0)[1];
    const run = refresh => checker.check_repository(fixture.api, SHARED_CONSUMER, null,
        "https://example.invalid/run", refresh);
    assert.equal(await run(false), false);
    assert.equal(fixture.statuses.get(`${SHARED_CONSUMER}:${coverage_context}`), "failure");
    assert.equal(fixture.statuses.get(`${SHARED_CONSUMER}:${material_context}`), "success");
    const initial_status_count = fixture.history.length;
    fixture.receipts.get(SHARED_REPOSITORY).push(await shared_receipt());
    reviews_available = false;
    assert.equal(await run(true), false);
    assert.equal(fixture.history.length, initial_status_count);

    reviews_available = true;
    assert.equal(await run(true), true);
    assert.equal(fixture.statuses.get(`${SHARED_CONSUMER}:${coverage_context}`), "success");
    assert.equal(fixture.statuses.get(`${SHARED_CONSUMER}:${material_context}`), "success");
    assert.equal(fixture.history.length, initial_status_count + 2);
});

test("scheduled refresh records contributor-fixable author declarations as checked failures", async () => {
    const cases = [
        { authors: "Additional authors: None\nAdditional authors: @author-b" },
        { authors: "Additional authors: @author-b," },
        { authors: "Additional authors: @missing-account" },
        { trailer: "Co-authored-by: Incomplete author attribution" }
    ];
    const context = checker.shared_status_context(0);
    for (const input of cases) {
        const fixture = shared_repository_api([await shared_receipt()]);
        const pull = pr();
        if (input.authors) {
            pull.body = pull.body.replace("Additional authors: None", input.authors);
        }
        const request = fixture.api.request;
        fixture.api.request = async (method, route, body) => {
            if (route === `/repos/${SHARED_CONSUMER}/pulls/${pull.number}`) { return pull; }
            if (route === "/users/missing-account") {
                const error = new Error("Synthetic unknown GitHub user");
                error.status = 404;
                throw error;
            }
            return request(method, route, body);
        };
        if (input.trailer) {
            const graphql = fixture.api.graphql;
            fixture.api.graphql = async () => {
                const response = await graphql();
                response.repository.pullRequest.commits.nodes[0].commit.message += `\n\n${input.trailer}`;
                return response;
            };
        }
        const run = () => checker.check_repository(fixture.api, SHARED_CONSUMER, null,
            "https://example.invalid/run", true);
        assert.equal(await run(), true);
        assert.equal(fixture.statuses.get(`${SHARED_CONSUMER}:${context}`), "failure");
        const initial_status_count = fixture.history.length;
        fixture.calls.length = 0;
        assert.equal(await run(), true);
        assert.equal(fixture.history.length, initial_status_count);
        assert.equal(fixture.calls.some(call => call.route.includes("/git/trees/")), false);
    }
});

test("unadopted, transferred, substituted and unavailable shared sources fail closed", async () => {
    for (const failure of ["unadopted", "owner", "identity", "unavailable"]) {
        const fixture = shared_repository_api([await shared_receipt()]);
        if (failure === "unadopted") { fixture.registries.get(SHARED_REPOSITORY).shared_signing.adopters = []; }
        const original = fixture.api.request;
        fixture.api.request = async (method, route, body) => {
            const answer = await original(method, route, body);
            if (route === `/repos/${SHARED_REPOSITORY}`) {
                if (failure === "owner")       { answer.owner.id += 1; }
                if (failure === "identity")    { answer.id += 1; }
                if (failure === "unavailable") { throw new Error("Synthetic shared-source outage"); }
            }
            return answer;
        };
        await assert.rejects(checker.check_repository(fixture.api, SHARED_CONSUMER, null, "https://example.invalid/run"));
        assert.equal(fixture.statuses.get(`${SHARED_CONSUMER}:${checker.status_contexts(0)[0]}`), "failure");
    }
});

test("late old-source green and a concurrent local correction cannot satisfy the advanced shared generation", async () => {
    const fixture = shared_repository_api([await shared_receipt()]);
    const original = fixture.api.request;
    let source_reads = 0;
    fixture.api.request = async (method, route, body) => {
        const answer = await original(method, route, body);
        if (route.startsWith(`/repos/${SHARED_REPOSITORY}/contents/coverage.json`) && ++source_reads === 2) {
            await checker.advance_shared_generation(fixture.api, SHARED_CONSUMER, CONSUMER_SHARED_RULESET, 0, "master", false);
            fixture.registries.get(SHARED_REPOSITORY).generation = 1;
            await checker.advance_required_generation(fixture.api, SHARED_CONSUMER, CONSUMER_RULESET, 0, "master");
        }
        return answer;
    };
    assert.equal(await checker.check_repository(fixture.api, SHARED_CONSUMER, null, "https://example.invalid/run"), true);
    assert.equal(fixture.statuses.get(`${SHARED_CONSUMER}:${checker.shared_status_context(0)}`), "success");
    const required = fixture.rulesets.get(`${SHARED_CONSUMER}/${CONSUMER_SHARED_RULESET}`).rules[0].parameters.required_status_checks;
    assert.ok(required.some(check => check.context === checker.shared_status_context(1) && check.integration_id === 15368));
    assert.equal(fixture.statuses.get(`${SHARED_CONSUMER}:${checker.shared_status_context(1)}`), undefined);
    assert.ok(fixture.rulesets.get(`${SHARED_CONSUMER}/${CONSUMER_RULESET}`).rules[0].parameters.required_status_checks
        .some(check => check.context === "unrelated-check" && check.integration_id === 18001));
});

test("source publication fences every adopter before changing rights and retries an interrupted fence", async () => {
    const fixture = shared_repository_api();
    const source = fixture.registries.get(SHARED_REPOSITORY);
    source.shared_signing.adopters.push({ repository: OTHER_CONSUMER, repository_id: 31002,
        ruleset_id: 92003, shared_ruleset_id: 93003 });
    fixture.registries.set(OTHER_CONSUMER, adopting_controls(31002));
    fixture.rulesets.set(`${OTHER_CONSUMER}/92003`, fixture.rule(0, false));
    fixture.rulesets.set(`${OTHER_CONSUMER}/93003`,
        structuredClone(fixture.rulesets.get(`${SHARED_CONSUMER}/${CONSUMER_SHARED_RULESET}`)));
    const directory = fs.mkdtempSync(path.join(require("node:os").tmpdir(), "synthetic-shared-controls-"));
    const filename = path.join(directory, "proposed.json");
    fs.writeFileSync(filename, JSON.stringify(source));
    const original = fixture.api.request;
    let interrupted = false;
    fixture.api.request = async (method, route, body) => {
        if (!interrupted && method === "PUT" && route === `/repos/${OTHER_CONSUMER}/rulesets/93003`) {
            interrupted = true;
            throw new Error("Synthetic interruption before all adopter fences");
        }
        return original(method, route, body);
    };
    try {
        await assert.rejects(checker.publish_records(fixture.api, SHARED_REPOSITORY, filename, SHARED_RULESET), /Synthetic interruption/);
        assert.equal(fixture.calls.some(call => call.method === "PUT" && call.route.includes("/contents/coverage.json")), false);
        await checker.publish_records(fixture.api, SHARED_REPOSITORY, filename, SHARED_RULESET);
        const published = fixture.calls.findIndex(call => call.method === "PUT" &&
            call.route === `/repos/${SHARED_REPOSITORY}/contents/coverage.json`);
        for (const repository of [SHARED_CONSUMER, OTHER_CONSUMER]) {
            assert.ok(fixture.calls.slice(0, published).some(call => call.method === "PUT" &&
                call.route.startsWith(`/repos/${repository}/rulesets/`) &&
                call.body.rules[0].parameters.required_status_checks.some(check => check.context === checker.shared_status_context(1))));
        }
        assert.equal(fixture.registries.get(SHARED_REPOSITORY).generation, 1);
    }
    finally { fs.rmSync(directory, { recursive: true, force: true }); }
});

test("new adoption installs the shared check before local reuse and preserves retained local records", async () => {
    const fixture = shared_repository_api();
    const proposed = structuredClone(fixture.registries.get(SHARED_REPOSITORY));
    delete fixture.registries.get(SHARED_REPOSITORY).shared_signing;
    delete fixture.registries.get(SHARED_CONSUMER).shared_signing;
    fixture.rulesets.set(`${SHARED_CONSUMER}/${CONSUMER_RULESET}`, fixture.rule(0, false));
    const directory = fs.mkdtempSync(path.join(require("node:os").tmpdir(), "synthetic-shared-adoption-"));
    const filename = path.join(directory, "proposed.json");
    fs.writeFileSync(filename, JSON.stringify(proposed));
    try {
        await checker.publish_records(fixture.api, SHARED_REPOSITORY, filename, SHARED_RULESET);
        const local = fixture.registries.get(SHARED_CONSUMER);
        assert.equal(local.shared_signing.role, "adopter");
        assert.equal(local.generation, 1);
        assert.deepEqual(local.online_signing, controls().online_signing);
        const required = [CONSUMER_RULESET, CONSUMER_SHARED_RULESET].flatMap(id =>
            fixture.rulesets.get(`${SHARED_CONSUMER}/${id}`).rules[0].parameters.required_status_checks);
        for (const context of [...checker.status_contexts(1), checker.shared_status_context(1)]) {
            assert.ok(required.some(check => check.context === context && check.integration_id === 15368));
        }
        const count = fixture.calls.filter(call => call.method === "PUT").length;
        await checker.complete_shared_adoption(fixture.api, fixture.registries.get(SHARED_REPOSITORY), TEXTS);
        assert.equal(fixture.calls.filter(call => call.method === "PUT").length, count);
    }
    finally { fs.rmSync(directory, { recursive: true, force: true }); }
    const altered = structuredClone(proposed);
    altered.shared_signing.adopters = [];
    assert.throws(() => checker.require_retained_records(proposed, altered), /fence all consumers/);
});

test("shared receipt has a separate immutable archive path and never rewrites repository-specific evidence", async () => {
    const saved = await shared_receipt();
    const { api, files } = receipt_store();
    await checker.append_receipt(api, SHARED_REPOSITORY, saved);
    const key = `/repos/${SHARED_REPOSITORY}/contents/assents/v1.2/${saved.comment_id}.json`;
    assert.ok(files.has(key));
    assert.equal(files.size, 1);
    const archived = JSON.parse(Buffer.from(files.get(key), "base64"));
    assert.deepEqual(archived, saved);
    assert.equal(await checker.append_receipt(api, SHARED_REPOSITORY, saved), false);
    assert.throws(() => checker.validate_receipt({ ...saved, agreement_text: saved.agreement_text + "Altered" },
        shared_controls(), TEXTS), /exact agreement version/);
});

test("adoption resumes after the source was published and a local record write failed", async () => {
    const fixture = shared_repository_api();
    const proposed = structuredClone(fixture.registries.get(SHARED_REPOSITORY));
    delete fixture.registries.get(SHARED_REPOSITORY).shared_signing;
    delete fixture.registries.get(SHARED_CONSUMER).shared_signing;
    fixture.rulesets.set(`${SHARED_CONSUMER}/${CONSUMER_RULESET}`, fixture.rule(0, false));
    const directory = fs.mkdtempSync(path.join(require("node:os").tmpdir(), "synthetic-shared-recovery-"));
    const filename = path.join(directory, "proposed.json");
    fs.writeFileSync(filename, JSON.stringify(proposed));
    const original = fixture.api.request;
    let interrupted = false;
    fixture.api.request = async (method, route, body) => {
        if (!interrupted && method === "PUT" && route === `/repos/${SHARED_CONSUMER}/contents/coverage.json`) {
            interrupted = true;
            throw new Error("Synthetic local adoption interruption");
        }
        return original(method, route, body);
    };
    try {
        await assert.rejects(checker.publish_records(fixture.api, SHARED_REPOSITORY, filename, SHARED_RULESET), /Synthetic local adoption/);
        assert.equal(fixture.registries.get(SHARED_REPOSITORY).generation, 1);
        assert.equal(fixture.registries.get(SHARED_CONSUMER).shared_signing, undefined);
        await checker.complete_shared_adoption(fixture.api, fixture.registries.get(SHARED_REPOSITORY), TEXTS);
        assert.equal(fixture.registries.get(SHARED_CONSUMER).shared_signing.role, "adopter");
        assert.equal(fixture.registries.get(SHARED_CONSUMER).generation, 1);
    }
    finally { fs.rmSync(directory, { recursive: true, force: true }); }
});

test("shared required checks reject a substituted status app or duplicate shared context", async () => {
    for (const failure of ["app", "duplicate"]) {
        const fixture = shared_repository_api();
        const checks = fixture.rulesets.get(`${SHARED_CONSUMER}/${CONSUMER_SHARED_RULESET}`)
            .rules[0].parameters.required_status_checks;
        const shared = checks.find(check => check.context === checker.shared_status_context(0));
        if (failure === "app") { shared.integration_id = 18001; }
        else { checks.push(structuredClone(shared)); }
        await assert.rejects(checker.advance_shared_generation(fixture.api,
            SHARED_CONSUMER, CONSUMER_SHARED_RULESET, 0, "master", false), /GitHub Actions/);
        assert.equal(fixture.calls.some(call => call.method === "PUT"), false);
    }
});

test("concurrent local and shared read-modify-write operations cannot overwrite each other's required fence", async () => {
    const fixture = shared_repository_api();
    const original = fixture.api.request;
    const waiting = [];
    fixture.api.request = async (method, route, body) => {
        const answer = await original(method, route, body);
        if (method === "GET" && route.includes("/rulesets/")) {
            await new Promise(resolve => {
                waiting.push(resolve);
                if (waiting.length === 2) { waiting.forEach(release => release()); }
            });
        }
        return answer;
    };
    await Promise.all([
        checker.advance_required_generation(fixture.api, SHARED_CONSUMER, CONSUMER_RULESET, 0, "master"),
        checker.advance_shared_generation(fixture.api, SHARED_CONSUMER, CONSUMER_SHARED_RULESET, 0, "master", false)
    ]);
    const local = fixture.rulesets.get(`${SHARED_CONSUMER}/${CONSUMER_RULESET}`)
        .rules[0].parameters.required_status_checks;
    const shared = fixture.rulesets.get(`${SHARED_CONSUMER}/${CONSUMER_SHARED_RULESET}`)
        .rules[0].parameters.required_status_checks;
    assert.ok(checker.status_contexts(1).every(context => local.some(check => check.context === context)));
    assert.deepEqual(shared, [{ context: checker.shared_status_context(1), integration_id: 15368 }]);
    const controls = shared_controls();
    controls.shared_signing.adopters[0].shared_ruleset_id = CONSUMER_RULESET;
    assert.throws(() => checker.validate_registry(controls, checker.SHARED_SCOPE.repository_id, TEXTS), /separate local and shared/);
    await assert.rejects(checker.advance_shared_generation({ request: original },
        SHARED_CONSUMER, CONSUMER_RULESET, 1, "master", false), /shared-only ruleset/);
});
