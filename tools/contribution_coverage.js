#!/usr/bin/env node
"use strict";

const fs   = require("node:fs");
const path = require("node:path");
const assent = require("./contribution_assent.js");
const { AGREEMENT_PATHS, require_value, sha256, text_digest, email_digest, valid_id,
    status_contexts, validate_registry, empty_registry, require_retained_records } = assent;
const RECORDS_BRANCH = "contribution-records";
const RECORDS_PATH   = "coverage.json";
const OWNER_IMPORT_RECORDS = "owner-import-reviews/v1";
const RECEIPT_ROOTS = ["assents/v1.1", "assents/v1.2", "form-assents/v1.2", OWNER_IMPORT_RECORDS];
const SOURCE_ROOT   = path.resolve(__dirname, "..");
class GitHub_api
{
    constructor(token)
    {
        require_value(typeof token === "string" && token.length > 0, "A GitHub API token is required.");
        this.token = token;
    }

    async request(method, route, body)
    {
        const response = await fetch(`https://api.github.com${route}`, {
            method,
            headers: {
                Authorization: `Bearer ${this.token}`,
                Accept: "application/vnd.github+json",
                "Content-Type": "application/json",
                "X-GitHub-Api-Version": "2022-11-28",
                "User-Agent": "Varinomics-contribution-coverage"
            },
            body: body === undefined ? undefined : JSON.stringify(body),
            signal: AbortSignal.timeout(30000)
        });
        if (!response.ok) {
            const error = new Error(`GitHub API ${method} ${route.split("?")[0]} failed (${response.status}).`);
            error.status = response.status;
            throw error;
        }
        return response.status === 204 ? null : response.json();
    }

    async graphql(query, variables)
    {
        const response = await this.request("POST", "/graphql", { query, variables });
        require_value(!response.errors && response.data, "GitHub could not return complete author metadata.");
        return response.data;
    }

    async list(route)
    {
        const items = [];
        for (let page = 1; ; ++page) {
            const separator = route.includes("?") ? "&" : "?";
            const batch = await this.request("GET", `${route}${separator}per_page=100&page=${page}`);
            require_value(Array.isArray(batch), "GitHub returned an incomplete list response.");
            items.push(...batch);
            if (batch.length < 100) {
                return items;
            }
        }
    }
}

const AUTHOR_FIELDS = `totalCount pageInfo { hasNextPage endCursor }
    nodes { email name user { databaseId login } }`;
const PR_AUTHORS_QUERY = `query($owner:String!, $name:String!, $number:Int!, $after:String) {
    repository(owner:$owner, name:$name) {
        pullRequest(number:$number) {
            headRefOid
            commits(first:100, after:$after) {
                totalCount pageInfo { hasNextPage endCursor }
                nodes { commit { oid message author { email }
                    authors(first:100) { ${AUTHOR_FIELDS} }
                } }
            }
        }
    }
}`;
const MORE_AUTHORS_QUERY = `query($owner:String!, $name:String!, $oid:GitObjectID!, $after:String) {
    repository(owner:$owner, name:$name) {
        object(oid:$oid) { ... on Commit { authors(first:100, after:$after) { ${AUTHOR_FIELDS} } } }
    }
}`;

class Author_declaration_error extends Error
{}

function advance_cursor(connection, previous, label)
{
    require_value(connection && Array.isArray(connection.nodes) && connection.pageInfo &&
        Number.isSafeInteger(connection.totalCount), `${label} metadata is incomplete.`);
    if (!connection.pageInfo.hasNextPage) {
        return null;
    }
    require_value(typeof connection.pageInfo.endCursor === "string" &&
        connection.pageInfo.endCursor !== previous && connection.nodes.length > 0,
        `${label} pagination did not advance.`);
    return connection.pageInfo.endCursor;
}

async function collect_actors(api, repository, pr)
{
    const [owner, name] = repository.split("/");
    const actors = [{ github_id: pr.user.id, login: pr.user.login }];
    const seen_commits = new Set();
    const seen_pages   = new Set();
    let after = null;
    let expected_commits;
    do {
        const data = await api.graphql(PR_AUTHORS_QUERY, { owner, name, number: pr.number, after });
        const pull = data.repository?.pullRequest;
        require_value(pull && pull.headRefOid === pr.head.sha, "The PR head changed during author enumeration.");
        const commits = pull.commits;
        const next = advance_cursor(commits, after, "PR commits");
        expected_commits ??= commits.totalCount;
        require_value(commits.totalCount === expected_commits, "The PR commit count changed during enumeration.");
        for (const item of commits.nodes) {
            const commit = item.commit;
            require_value(commit && !seen_commits.has(commit.oid), "PR commit pagination repeated a commit.");
            seen_commits.add(commit.oid);
            const authors = [...commit.authors.nodes];
            const author_count = commit.authors.totalCount;
            let author_cursor = advance_cursor(commit.authors, null, "Commit authors");
            const author_pages = new Set();
            while (author_cursor !== null) {
                require_value(!author_pages.has(author_cursor), "Commit author pagination repeated a page.");
                author_pages.add(author_cursor);
                const more = await api.graphql(MORE_AUTHORS_QUERY,
                    { owner, name, oid: commit.oid, after: author_cursor });
                const page = more.repository?.object?.authors;
                const cursor = advance_cursor(page, author_cursor, "Commit authors");
                require_value(page.totalCount === author_count, "The commit author count changed during enumeration.");
                authors.push(...page.nodes);
                author_cursor = cursor;
            }
            require_value(authors.length === author_count && authors.length > 0 &&
                authors[0].email === commit.author?.email,
                "GitHub returned an incomplete commit author/co-author list.");
            // GitHub recognises trailers; an attribution elsewhere in a message must not disappear.
            for (const line of commit.message.split(/\r?\n/)) {
                if (/^Co-authored-by\s*:/i.test(line)) {
                    const match = /^Co-authored-by:[ \t]*[^<>]+<([^<>]+)>[ \t]*$/i.exec(line);
                    if (!match) {
                        throw new Author_declaration_error(
                            "A Co-authored-by attribution is malformed. Correct the author identity.");
                    }
                    if (!authors.some(actor => actor.email.toLowerCase() === match[1].trim().toLowerCase())) {
                        authors.push({ email: match[1].trim(), user: null });
                    }
                }
            }
            for (const author of authors) {
                actors.push({ github_id: author.user?.databaseId, email: author.email,
                    login: author.user?.login });
            }
        }
        require_value(next === null || !seen_pages.has(next), "PR commit pagination repeated a page.");
        seen_pages.add(next);
        after = next;
    }
    while (after !== null);
    require_value(seen_commits.size === expected_commits && expected_commits === pr.commits &&
        expected_commits > 0, "The complete PR commit list could not be verified.");
    return actors;
}

async function contribution_ruleset(api, repository, ruleset_id, default_branch)
{
    const route = `/repos/${repository}/rulesets/${ruleset_id}`;
    const ruleset = await api.request("GET", route);
    const bypass_actors = ruleset.bypass_actors || [];
    const owner_bypass = bypass_actors.length === 1 &&
        bypass_actors[0].actor_type === "User" && bypass_actors[0].actor_id === 20025756 &&
        bypass_actors[0].bypass_mode === "always";
    require_value(ruleset.target === "branch" && ruleset.enforcement === "active" &&
        (bypass_actors.length === 0 || owner_bypass),
        "The contribution ruleset must be active with no bypass or only the recorded owner's direct-push bypass.");
    const refs = ruleset.conditions?.ref_name;
    require_value(refs && Array.isArray(refs.include) && refs.exclude?.length === 0 &&
        (refs.include.includes("~DEFAULT_BRANCH") || refs.include.includes(`refs/heads/${default_branch}`)),
        "The contribution ruleset must protect the default branch without exclusions.");
    const required = ruleset.rules.filter(rule => rule.type === "required_status_checks");
    require_value(required.length === 1, "The contribution ruleset needs one required-status rule.");
    return { route, ruleset, required: required[0] };
}

async function write_ruleset(api, selected)
{
    const { route, ruleset } = selected;
    await api.request("PUT", route, {
        name: ruleset.name, target: ruleset.target, enforcement: ruleset.enforcement,
        bypass_actors: ruleset.bypass_actors || [], conditions: ruleset.conditions, rules: ruleset.rules
    });
}

async function advance_required_generation(api, repository, ruleset_id, current_generation, default_branch)
{
    const selected = await contribution_ruleset(api, repository, ruleset_id, default_branch);
    const checks = selected.required.parameters.required_status_checks;
    const current = status_contexts(current_generation);
    const next    = status_contexts(current_generation + 1);
    const has_current = current.every(context => checks.some(check => check.context === context));
    const has_next    = next.every(context => checks.some(check => check.context === context));
    require_value(has_current !== has_next,
        "The contribution ruleset does not identify the current or interrupted-next records generation.");
    const active = has_current ? current : next;
    require_value(active.every(context => checks.some(check =>
        check.context === context && valid_id(check.integration_id))),
        "Required contribution checks must be bound to their GitHub Actions source app.");
    if (has_next) {
        return;
    }
    selected.required.parameters.required_status_checks = checks.map(check => {
        const index = current.indexOf(check.context);
        return index < 0 ? check : { ...check, context: next[index] };
    });
    // This is the publication boundary: old evidence can no longer satisfy the merge contract.
    await write_ruleset(api, selected);
}

async function advance_shared_generation(api, repository, ruleset_id, generation, default_branch, adopting)
{
    const selected = await contribution_ruleset(api, repository, ruleset_id, default_branch);
    const checks = selected.required.parameters.required_status_checks;
    const current = assent.shared_status_context(generation);
    const next    = assent.shared_status_context(generation + 1);
    const shared = checks.filter(check => /^cla\/shared-coverage \(records \d+\)$/.test(check.context));
    require_value(checks.length === shared.length,
        "The shared-only ruleset must be separate from local contribution checks.");
    require_value((shared.length === 1 && [current, next].includes(shared[0].context) &&
        shared[0].integration_id === 15368) || (adopting && shared.length === 0),
        "The adopter must require the current shared generation from GitHub Actions.");
    if (shared[0]?.context === next) {
        return;
    }
    selected.required.parameters.required_status_checks = shared.length === 0
        ? [...checks, { context: next, integration_id: 15368 }]
        : checks.map(check => check.context === current ? { ...check, context: next } : check);
    await write_ruleset(api, selected);
}

function agreement_texts()
{
    return Object.fromEntries(Object.entries(AGREEMENT_PATHS).map(([id, file]) =>
        [id, fs.readFileSync(path.join(SOURCE_ROOT, file), "utf8")]));
}

function decode_file(file)
{
    require_value(file.encoding === "base64" && typeof file.content === "string",
        "The complete signing evidence could not be read.");
    return JSON.parse(Buffer.from(file.content, "base64").toString("utf8"));
}

async function registry_snapshot(api, repository)
{
    const ref = await api.request("GET", `/repos/${repository}/git/ref/heads/${RECORDS_BRANCH}`);
    const file = await api.request("GET", `/repos/${repository}/contents/${RECORDS_PATH}?ref=${ref.object.sha}`);
    return { sha: ref.object.sha, registry: decode_file(file), file_sha: file.sha };
}

async function read_receipts(api, repository, snapshot, texts)
{
    const tree = await api.request("GET", `/repos/${repository}/git/trees/${snapshot.sha}?recursive=1`);
    require_value(Array.isArray(tree.tree) && tree.truncated === false,
        "The complete signing-receipt inventory could not be read.");
    const receipts = [];
    for (const entry of tree.tree) {
        if (RECEIPT_ROOTS.some(root => entry.path.startsWith(`${root}/`)) && entry.type === "blob") {
            require_value(/^(?:assents\/v1\.[12]|form-assents\/v1\.2|owner-import-reviews\/v1)\/\d+\.json$/.test(entry.path),
                "The signing evidence contains an unexpected receipt path.");
            const file = await api.request("GET", `/repos/${repository}/git/blobs/${entry.sha}`);
            const receipt = assent.validate_receipt(decode_file(file), snapshot.registry, texts);
            require_value(entry.path === receipt_path(receipt),
                "The signing-receipt identity does not match its immutable path.");
            receipts.push(receipt);
        }
    }
    return receipts;
}

function require_shared_owner(repo, repository_id)
{
    require_value(repo.id === repository_id && repo.owner?.id === assent.SHARED_SCOPE.owner_id,
        "Shared contribution coverage requires the adopted repository and current Varinomics owner identities.");
}

async function shared_snapshot(api, repository, repo, snapshot, texts)
{
    if (!snapshot.registry.shared_signing) {
        return null;
    }
    require_shared_owner(repo, snapshot.registry.repository_id);
    if (snapshot.registry.shared_signing.role === "source") {
        return { ...snapshot, repository };
    }
    const source = assent.SHARED_SCOPE.repository;
    require_shared_owner(await api.request("GET", `/repos/${source}`), assent.SHARED_SCOPE.repository_id);
    const shared = await registry_snapshot(api, source);
    validate_registry(shared.registry, assent.SHARED_SCOPE.repository_id, texts);
    require_value(shared.registry.shared_signing?.role === "source" &&
        shared.registry.shared_signing.adopters.some(adopter =>
            adopter.repository_id === repo.id && adopter.repository === repository),
        "The shared source has not adopted this repository identity.");
    return { ...shared, repository: source };
}

function receipt_path(receipt)
{
    if (receipt.kind === "owner-import-review") {
        return `${OWNER_IMPORT_RECORDS}/${receipt.event.run_id}.json`;
    }
    if (receipt.schema_version === 2) {
        return `form-assents/${assent.SHARED_VERSION}/${receipt.issue_id}.json`;
    }
    const version = receipt.agreement_id?.endsWith(assent.SHARED_VERSION) ? assent.SHARED_VERSION : assent.VERSION;
    return `assents/${version}/${receipt.comment_id}.json`;
}

async function append_receipt(api, repository, receipt)
{
    const route = `/repos/${repository}/contents/${receipt_path(receipt)}`;
    for (let attempt = 0; attempt < 5; ++attempt) {
        try {
            const existing = await api.request("GET", `${route}?ref=${RECORDS_BRANCH}`);
            const retained = decode_file(existing);
            if (receipt.kind === "owner-import-review") {
                const replay = { ...retained, event: { ...retained.event, run_attempt: receipt.event.run_attempt } };
                require_value(assent.canonical_json(replay) === assent.canonical_json(receipt),
                    "A retained owner import decision cannot be rewritten.");
                return false;
            }
            require_value(retained.id === receipt.id && retained.repository_id === receipt.repository_id &&
                retained.issue_number === receipt.issue_number && retained.issue_node_id === receipt.issue_node_id &&
                retained.issue_url === receipt.issue_url &&
                retained.github_id === receipt.github_id && retained.assent_text === receipt.assent_text &&
                retained.created_at === receipt.created_at && retained.agreement_sha256 === receipt.agreement_sha256 &&
                retained.head_sha === receipt.head_sha,
                "An independently retained creation receipt cannot be rewritten.");
            return false;
        }
        catch (error) {
            if (error.status !== 404) {
                throw error;
            }
        }
        try {
            await api.request("PUT", route, {
                branch: RECORDS_BRANCH,
                message: receipt.kind === "owner-import-review"
                    ? `Retain owner import authorization ${receipt.id}` : `Retain authenticated contribution assent ${receipt.id}`,
                content: Buffer.from(JSON.stringify(receipt, null, 2) + "\n").toString("base64")
            });
            return true;
        }
        catch (error) {
            if (error.status !== 409 || attempt === 4) {
                throw error;
            }
            await new Promise(resolve => setTimeout(resolve, 100 * 2 ** attempt));
        }
    }
}

async function retain_assent(api, repository, event, context)
{
    const snapshot = await registry_snapshot(api, repository);
    const texts = agreement_texts();
    validate_registry(snapshot.registry, event.repository?.id, texts);
    const receipt = await assent.capture_receipt(api, repository, event, context, snapshot.registry, texts);
    await append_receipt(api, repository, receipt);
    process.stdout.write(`Retained authenticated ${receipt.kind} creation receipt.\n`);
}

async function ingest_owner_import(api, repository, event, context)
{
    const repo = await api.request("GET", `/repos/${repository}`);
    const snapshot = await registry_snapshot(api, repository);
    const texts = agreement_texts();
    const registry = validate_registry(snapshot.registry, repo.id, texts);
    require_value(await shared_snapshot(api, repository, repo, snapshot, texts),
        "The repository has not adopted shared Varinomics contribution controls.");
    let receipt;
    try {
        receipt = await assent.capture_owner_import_review(api, repository, event, context, registry, repo);
    }
    catch (error) {
        if (error instanceof assent.Owner_import_input_error) {
            await clear_owner_import_label(api, repository, event.pull_request.number);
        }
        throw error;
    }
    await append_receipt(api, repository, receipt);
    process.stdout.write("Retained authenticated owner import authorization.\n");
    await clear_owner_import_label(api, repository, receipt.pull_request);
}

async function clear_owner_import_label(api, repository, number)
{
    // The label is a momentary action. Its retained receipt is the authorization.
    const label = encodeURIComponent(assent.OWNER_IMPORT_LABEL);
    try {
        await api.request("DELETE", `/repos/${repository}/issues/${number}/labels/${label}`);
    }
    catch (error) {
        if (error.status !== 404) {
            throw error;
        }
    }
}

async function ingest_form(api, repository, event, context)
{
    try {
        await retain_assent(api, repository, event, context);
    }
    catch (error) {
        if (error instanceof assent.Signing_form_error) {
            const route = `/repos/${repository}/issues/${event.issue.number}/comments`;
            const marker = "<!-- varinomics-cla-form-input -->";
            const comments = await api.list(route);
            if (!comments.some(comment => comment.user?.login === "github-actions[bot]" &&
                comment.user.type === "Bot" && comment.body.startsWith(marker)))
            {
                await api.request("POST", route, { body: `${marker}\nThe CLA acceptance was not recorded. ` +
                    `${error.message} Please submit a new signing form. Thank you.` });
            }
        }
        throw error;
    }
}

async function ingest_comment(api, repository, event, context)
{
    try {
        await retain_assent(api, repository, event, context);
    }
    catch (error) {
        if (event.issue?.pull_request && /^\/cla /.test(event.comment?.body || "")) {
            await api.request("POST", `/repos/${repository}/issues/${event.issue.number}/comments`, {
                body: `The CLA command was not recorded. ${error.message}`
            });
        }
        throw error;
    }
}

async function additional_actors(api, body)
{
    const lines = [...body.matchAll(/^Additional authors:[ \t]*(.*)$/gmi)];
    if (lines.length > 1) {
        throw new Author_declaration_error("Use one Additional authors line.");
    }
    if (lines.length === 0 || /^(none)?$/i.test(lines[0][1].trim())) {
        return [];
    }
    const handles = lines[0][1].split(",").map(item => item.trim().replace(/^@/, ""));
    if (!handles.every(item => /^[A-Za-z0-9][A-Za-z0-9-]{0,38}$/.test(item))) {
        throw new Author_declaration_error(
            "Additional authors use comma-separated GitHub handles, such as @alice, @bob.");
    }
    const actors = [];
    for (const handle of handles) {
        let user;
        try {
            user = await api.request("GET", `/users/${handle}`);
        }
        catch (error) {
            if (error.status !== 404) {
                throw error;
            }
            throw new Author_declaration_error("An additional author's GitHub account could not be found.");
        }
        require_value(valid_id(user.id), "An additional author could not be identified.");
        actors.push({ github_id: user.id, login: user.login });
    }
    return actors;
}

async function update_prompt(api, repository, pr, body, action_required)
{
    const comments = await api.list(`/repos/${repository}/issues/${pr.number}/comments`);
    const marker = "<!-- varinomics-contribution-check -->";
    const existing = comments.find(comment => comment.user?.login === "github-actions[bot]" &&
        comment.user.type === "Bot" && comment.body.startsWith(marker));
    if (existing?.body === body) {
        return;
    }
    if (existing) {
        await api.request("PATCH", `/repos/${repository}/issues/comments/${existing.id}`, { body });
    }
    else if (action_required) {
        await api.request("POST", `/repos/${repository}/issues/${pr.number}/comments`, { body });
    }
}

async function post_status(api, repository, head_sha, context, state, description, target_url)
{
    await api.request("POST", `/repos/${repository}/statuses/${head_sha}`,
        { context, state, description, target_url });
}

function checked_shared_records(target_url)
{
    return target_url?.match(/[?&]shared_records=([a-f0-9]{40})(?:&|$)/)?.[1];
}

async function unresolved_shared_heads(api, repository, pulls, context, shared_sha)
{
    const unresolved = new Map();
    for (const head of new Set(pulls.map(pr => pr.head.sha))) {
        const statuses = await api.request("GET", `/repos/${repository}/commits/${head}/statuses?per_page=100`);
        require_value(Array.isArray(statuses), "GitHub returned incomplete contribution check history.");
        const latest = new Map();
        for (const status of statuses) {
            if (status.creator?.id === 41898282 && !latest.has(status.context)) {
                latest.set(status.context, status);
            }
        }
        const shared = latest.get(context);
        if (shared?.state !== "success" &&
            !(shared?.state === "failure" && checked_shared_records(shared.target_url) === shared_sha))
        {
            unresolved.set(head, latest);
        }
    }
    return unresolved;
}

async function check_repository(api, repository, requested_number, target_url, refresh_shared = false)
{
    const repo = await api.request("GET", `/repos/${repository}`);
    const open = await api.list(`/repos/${repository}/pulls?state=open`);
    let pulls = open;
    if (requested_number !== null) {
        const requested = open.find(pr => pr.number === requested_number);
        require_value(requested, "The requested PR is not open.");
        pulls = open.filter(pr => pr.head.sha === requested.head.sha);
    }
    if (pulls.length === 0) {
        process.stdout.write("No open PRs need contribution checks.\n");
        return true;
    }
    let contexts = [];
    try {
        const snapshot = await registry_snapshot(api, repository);
        contexts = status_contexts(snapshot.registry.generation);
        if (!refresh_shared) {
            for (const head of new Set(pulls.map(pr => pr.head.sha))) {
                for (const context of contexts) {
                    await post_status(api, repository, head, context, "pending", "Checking contribution rights.", target_url);
                }
            }
        }
        const texts = agreement_texts();
        const registry = validate_registry(snapshot.registry, repo.id, texts);
        const shared = await shared_snapshot(api, repository, repo, snapshot, texts);
        let previous;
        if (registry.shared_signing?.role === "adopter") {
            contexts.push(assent.shared_status_context(shared.registry.generation));
            if (refresh_shared) {
                previous = await unresolved_shared_heads(api, repository, pulls, contexts[2], shared.sha);
                if (previous.size === 0) {
                    process.stdout.write("No open PRs need refreshed shared contribution checks.\n");
                    return true;
                }
                pulls = pulls.filter(pr => previous.has(pr.head.sha));
            }
            else {
                for (const head of new Set(pulls.map(pr => pr.head.sha))) {
                    await post_status(api, repository, head, contexts[2], "pending",
                        "Checking reusable contribution coverage.", target_url);
                }
            }
        }
        require_value(!refresh_shared || previous, "Shared coverage refresh requires an adopting repository.");
        const receipts = await read_receipts(api, repository, snapshot, texts);
        if (shared) {
            shared.receipts = shared.repository === repository
                ? receipts : await read_receipts(api, shared.repository, shared, texts);
        }
        const outcomes = new Map();
        for (const listed of pulls) {
            let pull = listed;
            let coverage = { coverage_ok: false, missing: [] };
            let evidence_verified = false;
            let material_ok = false;
            try {
                pull = await api.request("GET", `/repos/${repository}/pulls/${listed.number}`);
                require_value(pull.state === "open" && pull.head.sha === listed.head.sha,
                    "The PR head changed before checking; its next event will recheck the new head.");
                const results = await Promise.allSettled([
                    (async () => {
                        const actors = [...await collect_actors(api, repository, pull),
                            ...await additional_actors(api, pull.body || "")];
                        return assent.evaluate_coverage(pull, actors, registry, receipts, shared);
                    })(),
                    assent.review_material(api, repository, pull, registry, receipts)
                ]);
                if (results[0].status === "fulfilled") {
                    coverage = results[0].value;
                }
                if (results[1].status === "fulfilled") {
                    material_ok = results[1].value;
                }
                for (const result of results) {
                    if (result.status === "rejected") {
                        coverage.problem = true;
                        process.stderr.write(`PR #${pull.number}: ${result.reason.message}\n`);
                    }
                }
                const current = await api.request("GET", `/repos/${repository}/pulls/${pull.number}`);
                require_value(current.state === "open" && current.head.sha === pull.head.sha &&
                    text_digest(current.body || "") === text_digest(pull.body || ""),
                    "The PR head or disclosure changed during checking; the next event will recheck it.");
                evidence_verified = results.every(result =>
                    result.status === "fulfilled" || result.reason instanceof Author_declaration_error);
                if (!refresh_shared || evidence_verified) {
                    const action_required = !coverage.coverage_ok || !material_ok;
                    let owner_import = false;
                    if (!material_ok) {
                        try {
                            owner_import = await assent.offer_owner_import(api, repository, pull, registry, repo);
                        }
                        catch (error) {
                            process.stderr.write(`PR #${pull.number}: Could not offer owner import authorization: ${error.message}\n`);
                        }
                    }
                    await update_prompt(api, repository, pull,
                        assent.signing_prompt(pull, coverage, material_ok, shared, owner_import), action_required);
                }
            }
            catch (error) {
                coverage.coverage_ok = false;
                evidence_verified = false;
                material_ok = false;
                process.stderr.write(`PR #${listed.number}: ${error.message}\n`);
            }
            const combined = outcomes.get(listed.head.sha) ||
                { coverage_ok: true, evidence_verified: true, material_ok: true };
            combined.coverage_ok &&= coverage.coverage_ok;
            combined.evidence_verified &&= evidence_verified;
            combined.material_ok &&= material_ok;
            outcomes.set(listed.head.sha, combined);
            process.stdout.write(`PR #${listed.number}: contribution coverage ${coverage.coverage_ok ? "complete" : "incomplete"}; ` +
                `material disclosure and review ${material_ok ? "complete" : "incomplete"}.\n`);
        }
        const latest = await registry_snapshot(api, repository);
        require_value(assent.canonical_json(latest.registry) === assent.canonical_json(snapshot.registry),
            "Administrative rights evidence changed during checking; recheck under its new generation.");
        if (shared && shared.repository !== repository) {
            const latest_shared = await registry_snapshot(api, shared.repository);
            require_value(assent.canonical_json(latest_shared.registry) === assent.canonical_json(shared.registry),
                "Shared rights evidence changed during checking; recheck under its required generation.");
        }
        async function publish(head, context, state, description, url = target_url)
        {
            const prior = previous?.get(head).get(context);
            if (prior?.state === state && prior.description === description &&
                checked_shared_records(prior.target_url) === checked_shared_records(url))
            {
                return;
            }
            await post_status(api, repository, head, context, state, description, url);
        }
        for (const [head, outcome] of outcomes) {
            if (refresh_shared && !outcome.evidence_verified) {
                // Leave this already-blocked head eligible for retry instead of publishing a partial assessment.
                continue;
            }
            await publish(head, contexts[0], outcome.coverage_ok ? "success" : "failure",
                outcome.coverage_ok ? "All declared authors have contribution rights coverage." :
                    "Contribution coverage is incomplete. See the pull request for the next step.");
            await publish(head, contexts[1], outcome.material_ok ? "success" : "failure",
                outcome.material_ok ? "Material disclosure and any required import review are complete." :
                    "Check the material disclosure or import review in the pull request.");
            if (contexts.length === 3) {
                // Additive receipts can change the source ref without advancing the required context.
                const url = outcome.evidence_verified ? `${target_url}?shared_records=${shared.sha}` : target_url;
                await publish(head, contexts[2], outcome.coverage_ok ? "success" : "failure",
                    outcome.coverage_ok ? "All declared authors are covered under the current shared records." :
                        "Contribution coverage is missing under the current shared records.", url);
            }
        }
        return [...outcomes.values()].every(item =>
            refresh_shared ? item.evidence_verified : item.coverage_ok && item.material_ok);
    }
    catch (error) {
        if (refresh_shared) {
            // Selected heads were already blocked by shared coverage. Preserve their checks on infrastructure errors.
            throw error;
        }
        for (const head of new Set(pulls.map(pr => pr.head.sha))) {
            let failed_contexts = contexts;
            if (failed_contexts.length === 0) {
                const prior = await api.list(`/repos/${repository}/commits/${head}/statuses`);
                failed_contexts = [...new Set(prior.map(item => item.context).filter(context =>
                    /^(cla\/coverage|cla\/shared-coverage|contributions\/material-review) \(records \d+\)$/.test(context)))];
            }
            for (const context of failed_contexts) {
                await post_status(api, repository, head, context, "failure",
                    "Contribution evidence could not be verified; see the workflow log.", target_url);
            }
        }
        throw error;
    }
}

async function shared_adopters(api, registry, texts)
{
    const targets = [];
    for (const adopter of registry.shared_signing.adopters) {
        const repo = await api.request("GET", `/repos/${adopter.repository}`);
        require_shared_owner(repo, adopter.repository_id);
        const snapshot = await registry_snapshot(api, adopter.repository);
        validate_registry(snapshot.registry, repo.id, texts);
        require_value(!snapshot.registry.shared_signing || snapshot.registry.shared_signing.role === "adopter",
            "A shared adopter cannot replace another signing source.");
        targets.push({ adopter, repo, snapshot });
    }
    return targets;
}

async function write_registry(api, repository, snapshot, registry)
{
    await api.request("PUT", `/repos/${repository}/contents/${RECORDS_PATH}`, {
        branch: RECORDS_BRANCH, sha: snapshot.file_sha,
        content: Buffer.from(JSON.stringify(registry, null, 2) + "\n").toString("base64"),
        message: "Update controlled contribution rights evidence\n\nKeep corrections separate from additive online assent and advance the required merge generation before changing existing rights decisions."
    });
}

async function complete_shared_adoption(api, registry, texts)
{
    require_value(registry.repository_id === assent.SHARED_SCOPE.repository_id &&
        registry.shared_signing?.role === "source", "Resume adoption from the canonical shared source.");
    for (const { adopter, repo, snapshot } of await shared_adopters(api, registry, texts)) {
        const selected = await contribution_ruleset(api, adopter.repository, adopter.shared_ruleset_id, repo.default_branch);
        require_value(selected.required.parameters.required_status_checks.some(check =>
            check.context === assent.shared_status_context(registry.generation) && check.integration_id === 15368),
            "Every adopter must require the published shared generation before enabling reuse.");
        if (snapshot.registry.shared_signing) {
            continue;
        }
        const proposed = structuredClone(snapshot.registry);
        proposed.shared_signing = { schema_version: 1, scope_id: assent.SHARED_SCOPE.id,
            role: "adopter", source_repository_id: assent.SHARED_SCOPE.repository_id };
        validate_registry(proposed, repo.id, texts);
        require_retained_records(snapshot.registry, proposed);
        await advance_required_generation(api, adopter.repository, adopter.ruleset_id,
            snapshot.registry.generation, repo.default_branch);
        proposed.generation += 1;
        await write_registry(api, adopter.repository, snapshot, proposed);
    }
}

async function publish_records(api, repository, filename, ruleset_id)
{
    const repo = await api.request("GET", `/repos/${repository}`);
    const snapshot = await registry_snapshot(api, repository);
    const proposed = JSON.parse(fs.readFileSync(filename, "utf8"));
    require_value(proposed.generation === snapshot.registry.generation,
        "Edit a fresh copy of the current registry before publishing.");
    const texts = agreement_texts();
    validate_registry(proposed, repo.id, texts);
    require_retained_records(snapshot.registry, proposed);
    require_value(valid_id(ruleset_id), "--ruleset must identify the installed contribution ruleset.");
    if (proposed.shared_signing?.role === "source") {
        require_shared_owner(repo, assent.SHARED_SCOPE.repository_id);
        const targets = await shared_adopters(api, proposed, texts);
        // Separate ruleset resources prevent a concurrent local PUT from overwriting the shared fence.
        for (const { adopter, repo: target, snapshot: records } of targets) {
            await advance_shared_generation(api, adopter.repository, adopter.shared_ruleset_id,
                snapshot.registry.generation, target.default_branch, !records.registry.shared_signing);
        }
    }
    else
    if (proposed.shared_signing) {
        require_value(snapshot.registry.shared_signing?.role === "adopter",
            "Install new shared adoption through the source publication so its required check is fenced first.");
        const shared = await shared_snapshot(api, repository, repo, { ...snapshot, registry: proposed }, texts);
        await read_receipts(api, shared.repository, shared, texts);
    }
    await advance_required_generation(api, repository, ruleset_id, snapshot.registry.generation, repo.default_branch);
    proposed.generation += 1;
    await write_registry(api, repository, snapshot, proposed);
    if (proposed.shared_signing?.role === "source") {
        await complete_shared_adoption(api, proposed, texts);
    }
    process.stdout.write(`Published administrative records generation ${proposed.generation}.\n`);
}

async function bootstrap_records(api, repository, custodian)
{
    const repo = await api.request("GET", `/repos/${repository}`);
    const registry = empty_registry(repo.id, [custodian], agreement_texts());
    validate_registry(registry, repo.id, agreement_texts());
    const workflow = fs.readFileSync(path.join(SOURCE_ROOT, ".github/workflows/contribution-coverage.yml"), "utf8");
    const tree = await api.request("POST", `/repos/${repository}/git/trees`, { tree: [
        { path: RECORDS_PATH, mode: "100644", type: "blob", content: JSON.stringify(registry, null, 2) + "\n" },
        { path: ".github/workflows/contribution-coverage.yml", mode: "100644", type: "blob", content: workflow }
    ] });
    const commit = await api.request("POST", `/repos/${repository}/git/commits`, {
        message: "Create empty versioned online contribution records", tree: tree.sha, parents: []
    });
    await api.request("POST", `/repos/${repository}/git/refs`,
        { ref: `refs/heads/${RECORDS_BRANCH}`, sha: commit.sha });
}

function parse_options(args)
{
    const options = {};
    for (let index = 0; index < args.length; index += 2) {
        require_value(args[index].startsWith("--") && args[index + 1] !== undefined,
            "Options use --name value pairs.");
        const key = args[index].slice(2);
        require_value(options[key] === undefined, `Duplicate option --${key}.`);
        options[key] = args[index + 1];
    }
    return options;
}

async function main(args)
{
    const command = args[0];
    const options = parse_options(args.slice(1));
    if (command === "email-hash") {
        process.stdout.write(email_digest(options.email) + "\n");
        return;
    }
    if (command === "upgrade-empty-registry") {
        const previous = JSON.parse(fs.readFileSync(options.file, "utf8"));
        const upgraded = assent.upgrade_empty_registry(previous, agreement_texts());
        fs.writeFileSync(options.output, JSON.stringify(upgraded, null, 2) + "\n", "utf8");
        return;
    }
    if (command === "validate-records") {
        const registry = JSON.parse(fs.readFileSync(options.file, "utf8"));
        validate_registry(registry, registry.repository_id, agreement_texts());
        process.stdout.write("Online signing controls match the published agreement versions.\n");
        return;
    }
    const repository = options.repository || process.env.GITHUB_REPOSITORY;
    require_value(typeof repository === "string" && /^[A-Za-z0-9_.-]+\/[A-Za-z0-9_.-]+$/.test(repository),
        "Use --repository owner/name.");
    const api = new GitHub_api(process.env.GH_TOKEN || process.env.GITHUB_TOKEN);
    if (command === "bootstrap") {
        require_value(valid_id(Number(options.custodian)), "--custodian must be a verified GitHub account ID.");
        await bootstrap_records(api, repository, Number(options.custodian));
        return;
    }
    if (command === "publish-records") {
        await publish_records(api, repository, options.file, Number(options.ruleset));
        return;
    }
    if (command === "resume-shared-adoption") {
        require_value(repository === assent.SHARED_SCOPE.repository,
            "Resume shared adoption from its canonical source repository.");
        const repo = await api.request("GET", `/repos/${repository}`);
        require_shared_owner(repo, assent.SHARED_SCOPE.repository_id);
        const snapshot = await registry_snapshot(api, repository);
        const texts = agreement_texts();
        validate_registry(snapshot.registry, repo.id, texts);
        await complete_shared_adoption(api, snapshot.registry, texts);
        return;
    }
    if (command === "ingest") {
        const event = JSON.parse(fs.readFileSync(process.env.GITHUB_EVENT_PATH, "utf8"));
        const ingest = {
            issues: ingest_form,
            issue_comment: ingest_comment,
            pull_request_target: ingest_owner_import
        }[process.env.GITHUB_EVENT_NAME];
        require_value(ingest, "Ingest expects an authenticated contribution event.");
        await ingest(api, repository, event, { event_name: process.env.GITHUB_EVENT_NAME,
            run_id: process.env.GITHUB_RUN_ID, run_attempt: process.env.GITHUB_RUN_ATTEMPT,
            workflow_ref: process.env.GITHUB_WORKFLOW_REF });
        return;
    }
    require_value(command === "check" || command === "refresh-shared",
        "Use check, refresh-shared, ingest, bootstrap, publish-records, resume-shared-adoption, validate-records or upgrade-empty-registry.");
    const target_url = process.env.GITHUB_RUN_ID
        ? `https://github.com/${repository}/actions/runs/${process.env.GITHUB_RUN_ID}`
        : `https://github.com/${repository}/actions/workflows/contribution-coverage.yml`;
    const number = options["pull-request"] ? Number(options["pull-request"]) : null;
    require_value(number === null || valid_id(number), "--pull-request must identify an open PR.");
    const refresh_shared = command === "refresh-shared";
    require_value(!refresh_shared || number === null, "Refresh shared coverage for all unresolved PR heads.");
    if (!await check_repository(api, repository, number, target_url, refresh_shared)) {
        process.exitCode = 1;
    }
}

module.exports = { ...assent, GitHub_api, collect_actors, agreement_texts, registry_snapshot,
    read_receipts, append_receipt, ingest_form, ingest_comment, ingest_owner_import, additional_actors, check_repository,
    advance_required_generation, advance_shared_generation, shared_snapshot,
    complete_shared_adoption, publish_records, main };

if (require.main === module) {
    main(process.argv.slice(2)).catch(error => {
        process.stderr.write(`Contribution check: ${error.message}\n`);
        process.exitCode = 1;
    });
}
