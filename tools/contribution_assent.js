"use strict";

const crypto = require("node:crypto");

const VERSION = "v1.1";
const SHARED_VERSION = "v1.2";
const OWNER_IMPORT_LABEL = "Authorize Varinomics import";
const OWNER_IMPORT_DESCRIPTION = "I authorize publishing this Varinomics-owned material under this repository's license.";
const SHARED_SCOPE = Object.freeze({
    id: "varinomics-projects-v1.2", repository: "Varinomics/vnm_terminal_surface",
    repository_id: 1245772346, owner_id: 279548135
});
const AGREEMENT_PATHS = {
    "individual-v1.0": "docs/contributions/individual-cla-v1.0.md",
    "corporate-v1.0":  "docs/contributions/corporate-cla-v1.0.md",
    "individual-v1.1": "docs/contributions/individual-cla-v1.1.md",
    "corporate-v1.1":  "docs/contributions/corporate-cla-v1.1.md",
    "individual-v1.2": "docs/contributions/individual-cla-v1.2.md",
    "corporate-v1.2":  "docs/contributions/corporate-cla-v1.2.md"
};
const AGREEMENT_IDENTIFIERS = {
    "individual-v1.1": "Varinomics-ICLA-1.1",
    "corporate-v1.1":  "Varinomics-CCLA-1.1",
    "individual-v1.2": "Varinomics-ICLA-1.2",
    "corporate-v1.2":  "Varinomics-CCLA-1.2"
};

function require_value(condition, message)
{
    if (!condition) {
        throw new Error(message);
    }
}

function sha256(value)       { return crypto.createHash("sha256").update(value).digest("hex"); }
function text_digest(value) { return sha256(value.replace(/\r\n/g, "\n")); }
function valid_id(value)    { return Number.isSafeInteger(value) && value > 0; }
function valid_hash(value)  { return typeof value === "string" && /^[a-f0-9]{64}$/.test(value); }
function valid_head(value)  { return typeof value === "string" && /^[a-f0-9]{40}$/.test(value); }
function record_id(value)   { return typeof value === "string" && /^[A-Za-z0-9][A-Za-z0-9._:-]{2,159}$/.test(value); }
function receipt_id(value)  { return /^(?:comment|issue|owner-import)-\d+$/.test(value); }

function email_digest(email)
{
    require_value(typeof email === "string" && email.trim().includes("@"),
        "An author needs a GitHub-linked commit email or a verified identity mapping.");
    return sha256(email.trim().toLowerCase());
}

function timestamp(value, label)
{
    require_value(typeof value === "string" &&
        /^\d{4}-\d{2}-\d{2}T\d{2}:\d{2}:\d{2}(?:\.\d{3})?Z$/.test(value) &&
        Number.isFinite(Date.parse(value)), `${label} must be a UTC timestamp.`);
    return Date.parse(value);
}

function status_contexts(generation)
{
    require_value(Number.isSafeInteger(generation) && generation >= 0,
        "The coverage registry needs a nonnegative generation.");
    return ["cla/coverage", "contributions/material-review"].map(prefix => `${prefix} (records ${generation})`);
}

function shared_status_context(generation)
{
    status_contexts(generation);
    return `cla/shared-coverage (records ${generation})`;
}

function validate_shared_signing(registry)
{
    const shared = registry.shared_signing;
    if (!shared) {
        return;
    }
    require_value(shared.schema_version === 1 && shared.scope_id === SHARED_SCOPE.id,
        "Shared signing must identify the published cross-project scope.");
    if (shared.role === "source") {
        require_value(registry.repository_id === SHARED_SCOPE.repository_id &&
            valid_id(shared.signing_pull_request) && Array.isArray(shared.adopters),
            "Only the canonical source may retain shared assent and its adoption list.");
        const repositories = new Set([SHARED_SCOPE.repository_id]);
        for (const adopter of shared.adopters) {
            require_value(valid_id(adopter.repository_id) && !repositories.has(adopter.repository_id) &&
                /^Varinomics\/[A-Za-z0-9_.-]+$/.test(adopter.repository) && valid_id(adopter.ruleset_id) &&
                valid_id(adopter.shared_ruleset_id) && adopter.shared_ruleset_id !== adopter.ruleset_id,
                "Each adopter needs its stable identity and separate local and shared contribution rulesets.");
            repositories.add(adopter.repository_id);
        }
        require_value(["individual-v1.2", "corporate-v1.2"].every(id =>
            registry.agreements.some(agreement => agreement.id === id)),
            "Publish both cross-project agreements before enabling shared signing.");
        return;
    }
    require_value(shared.role === "adopter" && registry.repository_id !== SHARED_SCOPE.repository_id &&
        shared.source_repository_id === SHARED_SCOPE.repository_id,
        "An adopter must use the canonical shared signing source.");
}

function evidence(record, registry)
{
    require_value(record_id(record.id) && record_id(record.evidence_id) &&
        valid_hash(record.evidence_sha256) && registry.custodians.includes(record.verified_by),
        "An administrative exception or correction needs an identified custodian and retained evidence.");
    timestamp(record.verified_at, `${record.id}.verified_at`);
}

function validate_registry(registry, repository_id, texts)
{
    status_contexts(registry.generation);
    require_value(registry.schema_version === 1 && valid_id(repository_id) &&
        registry.repository_id === repository_id, "The coverage registry belongs to a different repository.");
    require_value(Array.isArray(registry.custodians) && registry.custodians.length > 0 &&
        registry.custodians.every(valid_id), "The registry needs identified record custodians.");
    require_value(Array.isArray(registry.agreements), "The registry needs its versioned agreement digests.");
    const ids = new Set();
    for (const agreement of registry.agreements) {
        require_value(record_id(agreement.id) && !ids.has(agreement.id) &&
            AGREEMENT_PATHS[agreement.id] === agreement.path &&
            typeof texts[agreement.id] === "string" && text_digest(texts[agreement.id]) === agreement.sha256,
            "A versioned agreement does not match its published text.");
        ids.add(agreement.id);
    }
    require_value(["individual-v1.1", "corporate-v1.1"].every(id => ids.has(id)),
        "The online individual and corporate agreements must be published before signing.");
    validate_shared_signing(registry);
    const online = registry.online_signing;
    require_value(online && online.schema_version === 1,
        "The repository has not enabled the online-signing capability.");
    for (const group of ["aliases", "exceptions", "invalid_receipts", "authority_endings"]) {
        require_value(Array.isArray(online[group]), `Online signing needs a ${group} array.`);
        for (const record of online[group]) {
            evidence(record, registry);
            require_value(!ids.has(record.id), "Administrative record IDs must be unique.");
            ids.add(record.id);
        }
    }
    const aliases = new Map();
    for (const alias of online.aliases) {
        require_value(valid_hash(alias.email_sha256) && valid_id(alias.github_id),
            "A verified alias must identify one commit-email hash and GitHub account.");
        if (alias.withdrawn_at !== null) {
            timestamp(alias.withdrawn_at, `${alias.id}.withdrawn_at`);
            continue;
        }
        require_value(!aliases.has(alias.email_sha256) || aliases.get(alias.email_sha256) === alias.github_id,
            "An active commit-email alias cannot identify two accounts.");
        aliases.set(alias.email_sha256, alias.github_id);
    }
    for (const exception of online.exceptions) {
        require_value(valid_id(exception.pull_request) && valid_head(exception.head_sha) &&
            (valid_id(exception.github_id) !== valid_hash(exception.email_sha256)) &&
            exception.rights_irrevocable === true && !("valid_until" in exception) &&
            ["varinomics-owned", "separately-licensed", "mechanical-bot"].includes(exception.basis) &&
            typeof exception.reason === "string" && exception.reason.trim().length > 0,
            "An exception needs durable rights for one exact author, PR and head.");
        if (exception.withdrawn_at !== null) {
            timestamp(exception.withdrawn_at, `${exception.id}.withdrawn_at`);
        }
    }
    for (const invalid of online.invalid_receipts) {
        require_value(receipt_id(invalid.receipt_id) &&
            typeof invalid.reason === "string" && invalid.reason.trim().length > 0,
            "An invalid receipt correction must identify the disputed receipt and reason.");
    }
    for (const ending of online.authority_endings) {
        require_value(receipt_id(ending.receipt_id) &&
            (ending.github_id === null || valid_id(ending.github_id)) &&
            typeof ending.reason === "string" && ending.reason.trim().length > 0 &&
            !("valid_until" in ending) && !("effective_at" in ending),
            "An authority ending identifies existing company evidence and stops automatic reliance immediately.");
    }
    return registry;
}

function empty_registry(repository_id, custodians, texts)
{
    return {
        schema_version: 1, generation: 0, repository_id, custodians,
        agreements: Object.entries(AGREEMENT_PATHS).map(([id, file]) =>
            ({ id, path: file, sha256: text_digest(texts[id]) })),
        online_signing: { schema_version: 1, aliases: [], exceptions: [], invalid_receipts: [], authority_endings: [] }
    };
}

function upgrade_empty_registry(previous, texts)
{
    require_value(!previous.online_signing && ["individuals", "corporations", "corporate_authorizations",
        "exceptions", "material_reviews"].every(group => Array.isArray(previous[group]) && previous[group].length === 0),
        "Automatic conversion is limited to the deployed registry with no executed signing evidence.");
    const next = empty_registry(previous.repository_id, previous.custodians, texts);
    next.generation = previous.generation;
    for (const agreement of previous.agreements) {
        require_value(next.agreements.some(item => item.id === agreement.id && item.sha256 === agreement.sha256),
            "Preserve every published agreement version during conversion.");
    }
    return next;
}

function parse_command(body)
{
    const text = body.trim();
    const individual = /^\/cla agree individual (v1\.[12])$/.exec(text);
    if (individual) {
        return { kind: "individual", agreement_id: `individual-${individual[1]}`, authors: [] };
    }
    const company = /^\/cla (agree corporate|authorize) (v1\.[12]) (\{[\s\S]*\})$/.exec(text);
    if (company) {
        let fields;
        try {
            fields = JSON.parse(company[3]);
        }
        catch {
            throw new Error("Use the copyable corporate CLA command with valid JSON company details.");
        }
        require_value(fields && !Array.isArray(fields), "Provide the exact company legal name.");
        require_value(Object.keys(fields).every(key => ["company", "role", "authors"].includes(key)),
            "Use only company, role and optional authors in the corporate command.");
        const command = corporate_assent(fields, company[2], company[1] === "authorize" ? "authorization" : "corporate");
        require_value(command.kind !== "authorization" || command.authors.length > 0,
            "An authorisation must identify at least one GitHub contributor.");
        return command;
    }
    const review = /^\/cla review imports ([a-f0-9]{40})$/.exec(text);
    if (review) {
        return { kind: "import-review", head_sha: review[1], authors: [] };
    }
    throw new Error("Use /cla agree or the import-review command exactly as shown in the contribution instructions.");
}

function corporate_assent(fields, version, kind, require_input = require_value)
{
    require_input(typeof fields.company === "string" && fields.company.trim().length > 0 &&
        fields.company.length <= 300 && !/[\u0000-\u001f]/.test(fields.company),
        "Provide the exact company legal name.");
    require_input(fields.role === undefined || (typeof fields.role === "string" && fields.role.length <= 300),
        "Provide a company signing role of at most 300 characters.");
    require_input(fields.authors === undefined || (Array.isArray(fields.authors) &&
        fields.authors.every(item => valid_id(item) ||
            (typeof item === "string" && /^@?[A-Za-z0-9][A-Za-z0-9-]{0,38}$/.test(item)))),
        "Authorisations use GitHub handles, such as @alice.");
    return { kind, agreement_id: `corporate-${version}`, company: fields.company.trim(),
        role: fields.role || "", authors: fields.authors || [] };
}

class Signing_form_error extends Error {}

function require_form_input(condition, message)
{
    if (!condition) {
        throw new Signing_form_error(message);
    }
}

function parse_signing_form(body)
{
    const [acceptance, legal_entity, signing_role, additional_authors, extra] =
        body.replace(/\r\n/g, "\n").trim().split(/\n\n(?=### )/);
    const checked = /^### CLA acceptance\n\n- \[[xX]\] ([^\n]+)$/.exec(acceptance)?.[1];
    if (checked === "I accept the Varinomics Individual CLA (Varinomics-ICLA-1.2) and make its grants and representations." &&
        legal_entity === undefined)
    {
        return { kind: "individual", agreement_id: "individual-v1.2", authors: [] };
    }

    const corporate_acceptance = "I accept the Varinomics Corporate CLA (Varinomics-CCLA-1.2) for myself and " +
        "the entity named below, and I confirm my authority to bind that entity.";
    require_form_input(checked === corporate_acceptance && extra === undefined,
        "The form must include the agreement checkbox selected.");
    const company = /^### Legal entity\n\n([^\n]+)$/.exec(legal_entity)?.[1]?.trim();
    const role    = /^### Signing role\n\n([^\n]+)$/.exec(signing_role)?.[1]?.trim();
    const authors = additional_authors === undefined ? "_No response_" :
        /^### Additional authors\n\n([^\n]+)$/.exec(additional_authors)?.[1]?.trim();
    require_form_input(company && company !== "_No response_", "Enter the exact company legal name.");
    require_form_input(role && role !== "_No response_" && !/[\u0000-\u001f]/.test(role), "Enter your signing role.");
    require_form_input(authors !== undefined, "List additional contributors as comma-separated GitHub handles.");
    return corporate_assent({
        company,
        role,
        authors: authors === "_No response_" ? [] : authors.split(",").map(author => author.trim())
    }, SHARED_VERSION, "corporate", require_form_input);
}

async function resolve_authors(api, authors, require_author = require_value)
{
    const resolved = [];
    for (const author of authors) {
        let user;
        try {
            user = await api.request("GET", valid_id(author)
                ? `/user/${author}` : `/users/${author.replace(/^@/, "")}`);
        }
        catch (error) {
            require_author(error.status !== 404, "Use existing GitHub accounts for additional contributors.");
            throw error;
        }
        require_value(valid_id(user.id) && typeof user.login === "string", "A named GitHub contributor could not be resolved.");
        require_author(user.type === "User", "Bot authors require a specific reviewed contribution exception.");
        resolved.push({ input: author, github_id: user.id, login: user.login, account_type: user.type });
    }
    return resolved;
}

async function maintainer(api, repository, login)
{
    const permission = await api.request("GET", `/repos/${repository}/collaborators/${encodeURIComponent(login)}/permission`);
    return ["admin", "maintain", "write"].includes(permission.permission);
}

async function capture_receipt(api, repository, event, context, registry, texts)
{
    const form = context.event_name === "issues";
    const submission = form ? event.issue : event.comment;
    const shared_source = registry.repository_id === SHARED_SCOPE.repository_id &&
        registry.shared_signing?.role === "source" && event.repository?.owner?.id === SHARED_SCOPE.owner_id;
    const creation_event = form
        ? event.action === "opened" && !event.issue?.pull_request && repository === SHARED_SCOPE.repository && shared_source
        : context.event_name === "issue_comment" && event.action === "created" && event.issue?.pull_request;
    require_value(creation_event && event.repository?.id === registry.repository_id &&
        valid_id(submission?.id) && valid_id(submission?.user?.id) &&
        submission.user.id === event.sender?.id && submission.user.type === "User" &&
        typeof submission.body === "string",
        form ? "Only an authenticated contributor's newly opened form in the canonical repository can record form assent."
            : "Only an authenticated human's newly created PR comment can record CLA assent.");
    const command = form ? parse_signing_form(submission.body) : parse_command(submission.body);
    if (command.agreement_id?.endsWith(SHARED_VERSION)) {
        require_value(shared_source,
            "Accept the cross-project agreement through the signing link in the contribution check.");
    }
    if (command.kind === "import-review") {
        require_value(await maintainer(api, repository, event.comment.user.login),
            "An import review must be recorded by a repository maintainer.");
        const pr = await api.request("GET", `/repos/${repository}/pulls/${event.issue.number}`);
        require_value(pr.head.sha === command.head_sha, "Review the current PR head before approving imported material.");
    }
    const source = form
        ? { schema_version: 2, id: `issue-${submission.id}`, issue_id: submission.id, issue_number: submission.number,
            issue_node_id: submission.node_id, issue_url: submission.html_url }
        : { schema_version: 1, id: `comment-${submission.id}`, comment_id: submission.id, pull_request: event.issue.number,
            comment_node_id: submission.node_id, comment_url: submission.html_url };
    const receipt = {
        ...source, repository_id: registry.repository_id, kind: command.kind,
        github_id: submission.user.id, login: submission.user.login,
        created_at: submission.created_at, assent_text: submission.body,
        event: { name: context.event_name, action: event.action, actor_id: event.sender.id,
            run_id: context.run_id, run_attempt: context.run_attempt, workflow_ref: context.workflow_ref },
        authorized_authors: await resolve_authors(api, command.authors, form ? require_form_input : require_value)
    };
    if (command.agreement_id) {
        const agreement = registry.agreements.find(item => item.id === command.agreement_id);
        require_value(agreement, "This agreement version is not enabled for this repository.");
        receipt.agreement_id         = command.agreement_id;
        receipt.agreement_identifier = AGREEMENT_IDENTIFIERS[command.agreement_id];
        receipt.agreement_sha256     = agreement.sha256;
        receipt.agreement_text       = texts[command.agreement_id].replace(/\r\n/g, "\n");
        if (command.agreement_id.endsWith(SHARED_VERSION)) {
            receipt.scope = { id: SHARED_SCOPE.id, owner_id: SHARED_SCOPE.owner_id,
                source_repository_id: SHARED_SCOPE.repository_id };
        }
    }
    if (command.company) {
        receipt.company = command.company;
        receipt.role    = command.role;
    }
    if (command.head_sha) {
        receipt.head_sha = command.head_sha;
    }
    validate_receipt(receipt, registry, texts);
    return receipt;
}

function validate_receipt(receipt, registry, texts)
{
    if (receipt.kind === "owner-import-review") {
        return validate_owner_import_review(receipt, registry);
    }
    const form = receipt.schema_version === 2;
    const valid_source = form
        ? valid_id(receipt.issue_id) && receipt.id === `issue-${receipt.issue_id}` &&
            valid_id(receipt.issue_number) && typeof receipt.issue_node_id === "string" &&
            receipt.issue_node_id.length > 0 &&
            receipt.issue_url === `https://github.com/${SHARED_SCOPE.repository}/issues/${receipt.issue_number}` &&
            receipt.event?.name === "issues" && receipt.event.action === "opened"
        : receipt.schema_version === 1 && valid_id(receipt.comment_id) && receipt.id === `comment-${receipt.comment_id}` &&
            valid_id(receipt.pull_request) && typeof receipt.comment_node_id === "string" &&
            receipt.comment_node_id.length > 0 && typeof receipt.comment_url === "string" &&
            receipt.comment_url.startsWith("https://github.com/") &&
            receipt.event?.name === "issue_comment" && receipt.event.action === "created";
    require_value(valid_source && receipt.repository_id === registry.repository_id && valid_id(receipt.github_id) &&
        typeof receipt.login === "string" && /^[A-Za-z0-9][A-Za-z0-9-]{0,38}$/.test(receipt.login) &&
        typeof receipt.assent_text === "string" &&
        receipt.event.actor_id === receipt.github_id && /^\d+$/.test(receipt.event.run_id) &&
        /^\d+$/.test(receipt.event.run_attempt) && typeof receipt.event.workflow_ref === "string",
        "A signing receipt lacks its authenticated creation event and stable contributor identity.");
    timestamp(receipt.created_at, `${receipt.id}.created_at`);
    const command = form ? parse_signing_form(receipt.assent_text) : parse_command(receipt.assent_text);
    if (command.agreement_id?.endsWith(SHARED_VERSION)) {
        require_value(registry.repository_id === SHARED_SCOPE.repository_id &&
            registry.shared_signing?.role === "source" && receipt.scope?.id === SHARED_SCOPE.id &&
            receipt.scope.owner_id === SHARED_SCOPE.owner_id &&
            receipt.scope.source_repository_id === SHARED_SCOPE.repository_id,
            "A shared receipt must retain its express cross-project scope and canonical source identity.");
    }
    else {
        require_value(receipt.scope === undefined,
            "Repository-specific assent and import review cannot acquire cross-project scope.");
    }
    require_value(command.kind === receipt.kind && command.company === receipt.company &&
        (command.role === undefined || command.role === receipt.role) && command.head_sha === receipt.head_sha &&
        Array.isArray(receipt.authorized_authors) && receipt.authorized_authors.every(item =>
            valid_id(item.github_id) && typeof item.login === "string") &&
        receipt.authorized_authors.length === command.authors.length &&
        receipt.authorized_authors.every((item, index) =>
            item.input === command.authors[index] && item.account_type === "User"),
        "A receipt must preserve the exact assent and resolved authorisations.");
    if (command.agreement_id) {
        const agreement = registry.agreements.find(item => item.id === command.agreement_id);
        require_value(agreement && receipt.agreement_id === command.agreement_id &&
            receipt.agreement_identifier === AGREEMENT_IDENTIFIERS[command.agreement_id] &&
            receipt.agreement_sha256 === agreement.sha256 &&
            text_digest(receipt.agreement_text) === agreement.sha256 &&
            text_digest(texts[command.agreement_id]) === agreement.sha256,
            "The retained receipt must match the exact agreement version and complete text.");
    }
    return receipt;
}

function active_receipts(receipts, registry)
{
    const invalid = new Set(registry.online_signing.invalid_receipts.map(item => item.receipt_id));
    return receipts.filter(receipt => !invalid.has(receipt.id));
}

function receipt_covers(id, registry, receipts)
{
    const active = active_receipts(receipts, registry);
    const company_usable = (receipt, id) => !registry.online_signing.authority_endings.some(ending =>
        ending.receipt_id === receipt.id && (ending.github_id === null || ending.github_id === id));
    const direct = active.some(receipt => receipt.github_id === id &&
        (receipt.kind === "individual" || (receipt.kind === "corporate" && company_usable(receipt, id))));
    const company = active.some(receipt => ["corporate", "authorization"].includes(receipt.kind) &&
        company_usable(receipt, id) &&
        receipt.authorized_authors.some(author => author.github_id === id) &&
        active.some(signer => signer.kind === "corporate" && signer.github_id === receipt.github_id &&
            signer.company === receipt.company && signer.agreement_id === receipt.agreement_id &&
            company_usable(signer, id) && Date.parse(signer.created_at) <= Date.parse(receipt.created_at)));
    return direct || company;
}

function evaluate_coverage(pr, actors, registry, receipts, shared = null)
{
    const missing = [];
    for (const actor of actors) {
        const alias = actor.github_id ? null : registry.online_signing.aliases.find(item =>
            item.withdrawn_at === null && item.email_sha256 === email_digest(actor.email));
        const id = actor.github_id || alias?.github_id;
        const exception = registry.online_signing.exceptions.some(item =>
            item.withdrawn_at === null && item.pull_request === pr.number && item.head_sha === pr.head.sha &&
            (id ? item.github_id === id : item.email_sha256 === email_digest(actor.email)));
        if (exception) {
            continue;
        }
        if (!id) {
            missing.push({ login: null, reason: "An unlinked commit author needs GitHub email association or a verified identity mapping." });
            continue;
        }
        const local = receipt_covers(id, registry, receipts);
        const reusable = shared && receipt_covers(id, shared.registry,
            shared.receipts.filter(receipt => receipt.agreement_id?.endsWith(SHARED_VERSION)));
        if (!local && !reusable) {
            missing.push({ github_id: id, login: actor.login || alias?.login || null,
                reason: "This contributor needs an individual assent or an applicable company authorisation." });
        }
    }
    const unique = [...new Map(missing.map(item => [item.github_id || item.reason, item])).values()];
    return { coverage_ok: unique.length === 0, missing: unique };
}

function visible_disclosure_text(body)
{
    let fence = null;
    let in_comment = false;
    return body.split(/\r?\n/).map(line => {
        const marker = /^ {0,3}(`{3,}|~{3,})(.*)$/.exec(line);
        if (fence) {
            if (marker && marker[1][0] === fence[0] && marker[1].length >= fence.length && !marker[2].trim()) {
                fence = null;
            }
            return "";
        }
        if (!in_comment && marker && (marker[1][0] === "~" || !marker[2].includes("`"))) {
            fence = marker[1];
            return "";
        }
        if (in_comment || /^ {0,3}<!--/.test(line)) {
            in_comment = !line.includes("-->");
            return "";
        }
        return line;
    }).join("\n");
}

function material_disclosure(body)
{
    const visible = visible_disclosure_text(body);
    const text_origins = [...visible.matchAll(/^Material origin:[ \t]*(original|imported-or-adapted)[ \t]*$/gmi)];
    const sections = visible.split(/^## Material origin[ \t]*$/gmi);
    const disclosure_section = sections.length === 2 ? sections[1].split(/^#{1,6}[ \t]+/m, 1)[0] : "";
    const options = [...disclosure_section.matchAll(
        /^- \[([ x])\][ \t]+(Original changes only|Includes imported or adapted material)[ \t]*$/gmi)];
    const checked = options.filter(option => option[1].toLowerCase() === "x");
    const choices = new Set(options.map(option => option[2].toLowerCase()));
    let origin;
    if (options.length === 2 && choices.size === 2 && checked.length === 1 && text_origins.length === 0) {
        origin = checked[0][2].toLowerCase() === "original changes only" ? "original" : "imported-or-adapted";
    }
    else
    if (sections.length <= 2 && options.length === 0 && text_origins.length === 1) {
        origin = text_origins[0][1].toLowerCase();
    }
    else {
        return { origin: null, paths: [] };
    }
    const lines = [...visible.matchAll(/^Provenance records:[ \t]*(.+)[ \t]*$/gmi)];
    const paths = lines.length === 1 && !/^none$/i.test(lines[0][1].trim())
        ? lines[0][1].split(",").map(item => item.trim().replace(/^`|`$/g, "")) : [];
    const invalid_paths = !paths.every(item => item.length > 0 && !item.startsWith("/") &&
        !item.split("/").includes("..") && !/[\u0000-\u001f\\]/.test(item));
    return { origin, paths, invalid_paths };
}

async function review_material(api, repository, pr, registry, receipts)
{
    const disclosure = material_disclosure(pr.body || "");
    if (disclosure.invalid_paths) {
        return false;
    }
    if (disclosure.origin === "original") {
        return true;
    }
    if (disclosure.origin !== "imported-or-adapted" || disclosure.paths.length === 0) {
        return false;
    }
    if (!await tracked_provenance(api, repository, pr.head.sha, disclosure.paths)) {
        return false;
    }
    const explicit = active_receipts(receipts, registry).filter(receipt =>
        receipt.pull_request === pr.number && receipt.head_sha === pr.head.sha);
    for (const receipt of explicit) {
        if (receipt.kind === "import-review" && await maintainer(api, repository, receipt.login)) {
            return true;
        }
        if (receipt.kind === "owner-import-review" && receipt.github_id === pr.user?.id &&
            canonical_json(receipt.provenance_paths) === canonical_json(provenance_paths(disclosure)) &&
            await owner_import_author(api, repository, pr.user, registry))
        {
            return true;
        }
    }
    const reviews = await api.list(`/repos/${repository}/pulls/${pr.number}/reviews`);
    const latest = new Map();
    for (const review of reviews) {
        if (["APPROVED", "CHANGES_REQUESTED", "DISMISSED"].includes(review.state)) {
            latest.set(review.user.id, review);
        }
    }
    for (const review of latest.values()) {
        if (review.state === "APPROVED" && review.commit_id === pr.head.sha &&
            await maintainer(api, repository, review.user.login))
        {
            return true;
        }
    }
    return false;
}

function provenance_paths(disclosure)
{
    return [...new Set(disclosure.paths)].sort();
}

async function tracked_provenance(api, repository, head, paths)
{
    const records = [];
    for (const file of paths) {
        const encoded = file.split("/").map(encodeURIComponent).join("/");
        try {
            const record = await api.request("GET", `/repos/${repository}/contents/${encoded}?ref=${head}`);
            if (record.type !== "file") {
                return null;
            }
            records.push(record);
        }
        catch (error) {
            if (error.status === 404) {
                return null;
            }
            throw error;
        }
    }
    return records;
}

function first_party_sources(records, organization)
{
    const sources = [];
    for (const record of records) {
        if (record.encoding !== "base64" || typeof record.content !== "string") {
            return null;
        }
        const visible = visible_disclosure_text(Buffer.from(record.content, "base64").toString("utf8"));
        const origins = [...visible.matchAll(/^(?:[-*][ \t]+)?(?:Source repository|Repository):[ \t]*(.+)$/gmi)];
        const source = origins.length === 1 &&
            /^https:\/\/github\.com\/([a-z0-9-]+)\/([a-z0-9_.-]+)\/?$/i.exec(origins[0][1].trim());
        if (!source || source[1].toLowerCase() !== organization?.toLowerCase() ||
            source[2] === "." || source[2] === "..")
        {
            return null;
        }
        sources.push(`${organization}/${source[2]}`);
    }
    return sources;
}

function is_owner_import_custodian(user, registry)
{
    return !!registry.shared_signing && user?.type === "User" && registry.custodians.includes(user.id);
}

async function owner_import_author(api, repository, user, registry)
{
    if (!is_owner_import_custodian(user, registry)) {
        return false;
    }
    const permission = await api.request("GET", `/repos/${repository}/collaborators/${encodeURIComponent(user.login)}/permission`);
    return permission.permission === "admin" && permission.user?.id === user.id;
}

async function offer_owner_import(api, repository, pr, registry, repo)
{
    if (repo.owner?.id !== SHARED_SCOPE.owner_id || !is_owner_import_custodian(pr.user, registry)) {
        return false;
    }
    const disclosure = material_disclosure(pr.body || "");
    if (disclosure.origin !== "imported-or-adapted" || disclosure.invalid_paths || !disclosure.paths.length ||
        !await owner_import_author(api, repository, pr.user, registry))
    {
        return false;
    }
    const records = await tracked_provenance(api, repository, pr.head.sha, provenance_paths(disclosure));
    return !!(records && first_party_sources(records, repo.owner.login));
}

class Owner_import_input_error extends Error {}

function require_owner_import(condition, message)
{
    if (!condition) {
        throw new Owner_import_input_error(message);
    }
}

async function capture_owner_import_review(api, repository, event, context, registry, repo)
{
    const pr = event.pull_request;
    const author = event.sender;
    require_value(context.event_name === "pull_request_target" && event.action === "labeled" &&
        event.label?.name === OWNER_IMPORT_LABEL && event.label.description === OWNER_IMPORT_DESCRIPTION &&
        repo.id === registry.repository_id && repo.owner?.id === SHARED_SCOPE.owner_id &&
        event.repository?.id === repo.id && pr?.base?.repo?.id === repo.id &&
        valid_id(pr.number) && valid_id(pr.id) && valid_head(pr.head?.sha) &&
        context.workflow_ref === `${repository}/.github/workflows/contribution-coverage.yml@refs/heads/${repo.default_branch}`,
        "Use the repository's authorization label on your own open pull request.");
    require_owner_import(pr.state === "open" && author?.id === pr.user?.id &&
        await owner_import_author(api, repository, author, registry),
        "Only the pull request author who is an authorized Varinomics records custodian and administrator can record this decision.");
    const current = await api.request("GET", `/repos/${repository}/pulls/${pr.number}`);
    const disclosure = material_disclosure(pr.body || "");
    const paths = provenance_paths(disclosure);
    require_owner_import(current.id === pr.id && current.state === "open" && current.user?.id === author.id &&
        current.base?.repo?.id === repo.id && current.head.sha === pr.head.sha &&
        text_digest(current.body || "") === text_digest(pr.body || ""),
        "The pull request changed after you selected the label. Review the current revision and select it again.");
    require_owner_import(disclosure.origin === "imported-or-adapted" && !disclosure.invalid_paths && paths.length > 0,
        "Disclose the imported material and its tracked provenance before authorizing it.");
    const records = await tracked_provenance(api, repository, pr.head.sha, paths);
    require_owner_import(records, "Disclose the imported material and its tracked provenance before authorizing it.");
    const sources = first_party_sources(records, repo.owner.login);
    require_owner_import(sources, "The authorization label is for disclosed sources in Varinomics repositories.");
    const license = await api.request("GET", `/repos/${repository}/contents/LICENSE?ref=${pr.head.sha}`);
    require_owner_import(license.type === "file" && valid_head(license.sha),
        "The receiving repository's licence must be tracked in the pull request.");
    return validate_owner_import_review({
        schema_version: 1, id: `owner-import-${context.run_id}`, kind: "owner-import-review",
        repository_id: repo.id, owner_id: repo.owner.id, pull_request: pr.number,
        head_sha: pr.head.sha, provenance_paths: paths, source_repositories: sources, licence_blob_sha: license.sha,
        github_id: author.id, login: author.login, label: event.label.name, assent_text: event.label.description,
        event: { name: context.event_name, action: event.action, actor_id: author.id, run_id: context.run_id,
            run_attempt: context.run_attempt, workflow_ref: context.workflow_ref }
    }, registry);
}

function validate_owner_import_review(receipt, registry)
{
    require_value(receipt.schema_version === 1 && receipt.id === `owner-import-${receipt.event?.run_id}` &&
        receipt.repository_id === registry.repository_id && receipt.owner_id === SHARED_SCOPE.owner_id &&
        valid_id(receipt.pull_request) && valid_head(receipt.head_sha) && valid_head(receipt.licence_blob_sha) &&
        Array.isArray(receipt.provenance_paths) && receipt.provenance_paths.length > 0 &&
        receipt.provenance_paths.every(file => typeof file === "string" && file.length > 0) &&
        Array.isArray(receipt.source_repositories) &&
        receipt.source_repositories.length === receipt.provenance_paths.length &&
        receipt.source_repositories.every(repo => typeof repo === "string" && /^Varinomics\/[A-Za-z0-9_.-]+$/i.test(repo)) &&
        valid_id(receipt.github_id) && typeof receipt.login === "string" &&
        /^[A-Za-z0-9][A-Za-z0-9-]{0,38}$/.test(receipt.login) &&
        receipt.label === OWNER_IMPORT_LABEL && receipt.assent_text === OWNER_IMPORT_DESCRIPTION &&
        receipt.event?.name === "pull_request_target" && receipt.event.action === "labeled" &&
        receipt.event.actor_id === receipt.github_id && /^\d+$/.test(receipt.event.run_id) &&
        /^\d+$/.test(receipt.event.run_attempt) && typeof receipt.event.workflow_ref === "string",
        "An owner import receipt must retain its authorization and the exact reviewed pull request revision.");
    return receipt;
}

function signing_prompt(pr, outcome, material_ok, shared = null, owner_import = false)
{
    const repository = `https://github.com/${SHARED_SCOPE.repository}`;
    const docs = `${repository}/blob/master/docs/contributions/`;
    const forms = `${repository}/issues/new?template=`;
    const uncovered = outcome.missing.filter(item => item.github_id);
    let body = "<!-- varinomics-contribution-check -->\n";
    if (outcome.problem) {
        body += "Please check the workflow details and correct any author or provenance information it could not verify.\n\n";
    }
    if (uncovered.length > 0) {
        const who = uncovered.map(item => item.login ? `@${item.login}` : "a declared author").join(", ");
        body += `CLA coverage is needed for ${who}. `;
        if (shared) {
            body += `Please review and accept the [individual CLA](${forms}cla-individual-${SHARED_VERSION}.yml) ` +
                `or [company CLA](${forms}cla-corporate-${SHARED_VERSION}.yml) once. ` +
                "Future pull requests in adopting repositories reuse your acceptance in the same capacity.\n\n";
        }
        else {
            body += `Please read the [individual CLA](${docs}individual-cla-${VERSION}.md) or ` +
                `[company CLA](${docs}corporate-cla-${VERSION}.md) and the [privacy notice](${docs}privacy.md). ` +
                `Accept once in this repository with \`/cla agree individual ${VERSION}\` or ` +
                `\`/cla agree corporate ${VERSION} {"company":"Exact legal entity","role":"Signing authority"}\`.\n\n`;
        }
    }
    if (outcome.missing.some(item => !item.github_id)) {
        body += "Please link any unrecognised commit email to the author's GitHub account or have the identity verified.\n\n";
    }
    if (!material_ok) {
        const disclosure = material_disclosure(pr.body || "");
        if (!disclosure.origin) {
            body += "Please select one **Material origin** checkbox in the pull request description. " +
                "If it uses a `Material origin:` line, enter `original` or `imported-or-adapted`.\n";
        }
        else
        if (disclosure.paths.length === 0 || disclosure.invalid_paths) {
            body += "Please list the tracked, repository-relative provenance files under `Provenance records:`.\n";
        }
        else
        if (owner_import) {
            body += `Please choose **Labels → ${OWNER_IMPORT_LABEL}** to confirm that Varinomics owns the material ` +
                "and authorizes publishing it under this repository's licence.\n";
        }
        else {
            body += "Please have a maintainer verify the provenance and licence obligations, then approve this revision in GitHub. " +
                `[Import review instructions](${docs}administration.md#authorship-and-third-party-review)\n`;
        }
    }
    if (outcome.coverage_ok && material_ok) {
        body += "All declared authors are covered. The material disclosure and any required import review are complete.\n";
    }
    return body;
}

function canonical_json(value)
{
    if (Array.isArray(value)) {
        return `[${value.map(canonical_json).join(",")}]`;
    }
    if (value !== null && typeof value === "object") {
        return `{${Object.keys(value).sort().map(key =>
            `${JSON.stringify(key)}:${canonical_json(value[key])}`).join(",")}}`;
    }
    return JSON.stringify(value);
}

function require_retained_records(previous, proposed)
{
    require_value(previous.repository_id === proposed.repository_id && previous.custodians.every(id =>
        proposed.custodians.includes(id)), "Preserve the repository identity and historical custodians.");
    for (const agreement of previous.agreements) {
        require_value(proposed.agreements.some(item => canonical_json(item) === canonical_json(agreement)),
            "Retain every published agreement version and digest.");
    }
    if (previous.shared_signing) {
        require_value(proposed.shared_signing &&
            previous.shared_signing.role === proposed.shared_signing.role,
            "Preserve the adopted shared signing source and its correction boundary.");
        for (const adopter of previous.shared_signing.adopters || []) {
            require_value(proposed.shared_signing.adopters.some(item =>
                canonical_json(item) === canonical_json(adopter)),
                "Retain every adopter identity and ruleset so shared corrections fence all consumers.");
        }
    }
    if (!previous.online_signing) {
        require_value(["individuals", "corporations", "corporate_authorizations", "exceptions", "material_reviews"]
            .every(group => Array.isArray(previous[group]) && previous[group].length === 0),
            "Automatic conversion is limited to the deployed registry with no executed signing evidence.");
        return;
    }
    for (const group of ["aliases", "exceptions", "invalid_receipts", "authority_endings"]) {
        for (const record of previous.online_signing[group]) {
            const replacement = proposed.online_signing[group].find(item => item.id === record.id);
            require_value(replacement, "Retained administrative evidence cannot be deleted.");
            const retained = { ...replacement };
            if (record.withdrawn_at === null && retained.withdrawn_at !== null) {
                retained.withdrawn_at = null;
            }
            require_value(canonical_json(record) === canonical_json(retained),
                "Retained evidence is immutable; append a correction and withdraw the mistaken assertion.");
        }
    }
}

module.exports = {
    VERSION, SHARED_VERSION, SHARED_SCOPE, AGREEMENT_PATHS, OWNER_IMPORT_LABEL, OWNER_IMPORT_DESCRIPTION,
    Signing_form_error,
    require_value, sha256, text_digest, email_digest, valid_id, valid_hash,
    timestamp, status_contexts, validate_registry, empty_registry, upgrade_empty_registry,
    parse_command, capture_receipt, capture_owner_import_review, offer_owner_import, Owner_import_input_error,
    validate_receipt, evaluate_coverage, review_material,
    signing_prompt, require_retained_records, canonical_json, shared_status_context
};
