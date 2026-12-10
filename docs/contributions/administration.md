# Contribution agreement administration

This procedure administers the [contribution policy](contribution-policy.md).
Ordinary contributors use the linked GitHub signing form. Maintainers do
not manually register each signer or publish a separate material-review
record for every change.

## Automatic acceptance and evidence

The trusted CLA workflow asks uncovered contributors to read the applicable
[individual](individual-cla-v1.2.md) or
[corporate](corporate-cla-v1.2.md) agreement and submit the signing form.
It checks the exact acceptance in the authenticated issue-creation event
and closes the signing issue after saving its receipt. Version 1.2 acceptance
is recorded on the canonical source repository's
protected `contribution-records` branch and reused across adopting Projects
under the same agreement version and contributing capacity. Version 1.1
receipts remain repository-specific and are retained unchanged.

Keep the exact agreement bytes and SHA-256 digest with each acceptance.
Agreement text is canonical UTF-8 with LF line endings. Preserve the
authenticated numeric actor ID and login, exact assent, acceptance time,
source event and issue or comment identity, repository scope, agreement
identifier/version and digest, and applicable corporate name and authority
statement. Corporate authorisations also identify the covered accounts and
work. The retained receipt and agreement snapshot survive later edits or
deletion of the source issue or comment.

Form receipts are retained at `form-assents/v1.2/ISSUE_ID.json`, keyed by the
numeric issue ID. Comment receipts remain at `assents/v1.1/COMMENT_ID.json`
for repository-specific acceptance and import review and
`assents/v1.2/COMMENT_ID.json` for cross-project acceptance and authorisation.
Each agreement receipt retains the accepted text and workflow run/event
reference. Shared receipts also retain the explicit scope and numeric
source and organisation identities.

The record branch uses the repository's existing write permissions:
authorised repository writers and trusted automation using the repository's
privileged, repository-scoped `GITHUB_TOKEN` can update it. Repository writers
and workflow editors are trusted maintainers within that boundary. Ordinary
fork contributors without repository write access cannot update the records
or choose the privileged workflow token's permissions.

The automatic writer is **GitHub Actions**, app ID **15368**; it is not a
separate actor allowlist enforced by a record-branch update ruleset.
**imakris**, numeric account ID **20025756**, is the current human writer and
configured correction custodian. Correction records must name a configured
custodian as verifier; tooling validates that declared verifier. Those roles
confer no personal CLA coverage or ownership exemption. Retain the record
branch's no-force-push and no-deletion history rules. Proposing check or record
changes in a product pull request does not grant that contribution coverage.

The product branch's pull-request and required-check rules give only
**imakris**, numeric account ID **20025756**, an owner bypass for ordinary
direct maintenance pushes. Those pushes require no CLA acceptance and create
no assent record. GitHub's always-bypass permission also allows that owner
to override a pull request explicitly; it is not limited to direct pushes.
Ordinary contributor pull requests retain their automated coverage checks.
Keep a separate default-branch no-force-push and no-deletion guard without a
bypass. Owner access does not grant third-party rights or waive the policy's
external-author coverage and import-review obligations.

Retain a recoverable copy of the accepted agreement snapshots and records.
Verify recovery when maintaining that storage. Additional private documents
are not a routine prerequisite; retain them privately only when an actual
authority question, correction, separate permission or legal matter needs
them. Follow [privacy and retention](privacy.md).

## Shared adoption and corrections

The canonical public source is `Varinomics/vnm_terminal_surface`, repository
ID `1245772346`, within the Varinomics organisation, ID `279548135`. A matching
name alone is insufficient. Consumers verify both numeric identities and the
source's explicit adoption list before using its v1.2 receipts. They do not
reuse its v1.1 receipts, commit-email aliases, exact-head exceptions or import
approvals. Their own existing receipts and identity records remain applicable.

To enable the source, retain its existing `coverage.json` fields and published
agreement entries, add the two v1.2 agreement paths and actual text digests,
then add this `shared_signing` object. Use the real signing pull request and
the exact repository IDs and contribution rulesets being adopted:

```json
{
  "schema_version": 1,
  "scope_id": "varinomics-projects-v1.2",
  "role": "source",
  "signing_pull_request": 71,
  "adopters": [
    {
      "repository": "Varinomics/vnm_terminal",
      "repository_id": 1245712579,
      "ruleset_id": 26672865,
      "shared_ruleset_id": null
    }
  ]
}
```

Retain the published source signing pull-request number in these controls.
It identifies the comment route described in the published agreements.
Create a separate shared-only required-status
ruleset for each adopter and replace `shared_ruleset_id: null` with its actual
ID before publishing. It must differ from the local contribution ruleset ID.
Give it the same default-branch coverage and existing owner direct-maintenance
policy, without broadening bypass access. It initially requires the next source
`cla/shared-coverage (records N)` context, bound to GitHub Actions app `15368`.
An unset ID is rejected rather than installing partial protection.

This control object is an adoption decision,
not an executed contributor agreement. It contains no assent or ownership
assertion. New Projects can be added later without making existing v1.2 signers
accept again. Keep every existing adopter entry so later corrections still
reach its required checks; repository renames or ruleset replacement require
an explicit migration preserving that correction boundary.

Publish with the existing `publish-records` command against the source and its
contribution ruleset. The administrator's token must be authorised for the
source and each listed adopter's records and rulesets. Contributor workflows
retain their repository-scoped tokens; they acquire no cross-repository write
permission. Do not put an administrator token into those workflows.

Publication first advances every adopter's required
`cla/shared-coverage (records N)` context in its separate shared-only ruleset
to the next source generation, bound to GitHub Actions app `15368`. It then
advances the source's own required
generation and publishes the source controls. Only after those fences exist
does it enable new adopters' local `shared_signing` reference and advance their
local generation. Existing local coverage and material-review contexts remain
required in their existing local ruleset. Local and source administrators
write distinct ruleset resources, so concurrent whole-ruleset updates cannot
overwrite each other's required contexts. An old shared result cannot satisfy
a new source correction.

Use this same source publication path for disputed shared receipts and ended
shared corporate authority. Retain the original receipt and append the
correction to the source controls. Additive genuine assent creates no new
control generation and requires no repository-by-repository signature.
Source corrections never approve imported material or provide another rights
holder's permission.

If publication fails before the source changes, retry with the still-current
proposed source controls. Already advanced required contexts remain closed
and the tool recognises that interrupted-next state. If the source changed
but a new adopter's local installation was interrupted, run:

```text
node tools/contribution_coverage.js resume-shared-adoption --repository Varinomics/vnm_terminal_surface
```

This verifies the required shared generation before completing local adoption;
it neither changes assent nor rewinds a required check. After publication,
run each affected repository's Contribution coverage workflow for pending
pull requests. Each adopting repository checks new acceptance records on
ordinary PR events and periodically rechecks open PRs with missing shared
coverage. Both use the adopter's own repository-scoped token.

When adding an adopter, copy the scheduled refresh setting from
[Terminal's Contribution coverage workflow](https://github.com/Varinomics/vnm_terminal/blob/master/.github/workflows/contribution-coverage.yml).
Where the repository limits Actions events, allow `schedule` for that
workflow.

### Owner contributions

The existing owner route for ordinary direct maintenance pushes remains
available without a CLA or a fabricated acceptance receipt. It confers no
third-party rights. For pull requests, reuse the owner's applicable genuine
individual/corporate receipt, or document a sufficient separately established
rights basis through the existing exact-contribution exception procedure.
Ownership of a GitHub account, repository or company does not itself prove
ownership of every author's work. Do not populate an owner exception merely
because that account can administer the repository. Imports still require
actual licence and permission review.

## Individual and company capacity

An individual acceptance grants the rights that person controls. A corporate
acceptance names the Entity and explicitly represents permission to
contribute and authority to bind it to the CLA. It grants the accepting
person's and Entity's relevant rights together; do not require an additional
individual CLA for those same rights. Ordinary acceptance is recorded from
that explicit representation without mandatory postal details, identity
documents, emailed signatures or custodian approval.

If the contributor cannot bind the Entity, an authorised representative may
accept online for the Entity and identify the additional contributors and
covered work. A roster is needed only for that additional-author route.
The representative cannot grant personal or other third-party rights they
do not control. Obtain those rights through the relevant author's own
acceptance or a sufficient separate grant. A new employer or rights holder
requires new appropriate acceptance; company affiliation alone does not
extend an existing grant to another Entity.

The corporate signing form accepts the GitHub handles of other authors whose
rights the representative controls. A representative with a matching
corporate acceptance can later use
`/cla authorize v1.2 {"company":"Exact legal entity","authors":["@alice"]}`.
The workflow processes authenticated creation events and resolves each named
handle to its numeric GitHub identity in the retained record. The accepting
representative must actually control the stated rights.

Ordinary review should resolve a concrete ambiguity or contradiction in the
rights statements. Ask for additional authority evidence when there is an
actual reason to question the representation, rather than requiring everyone
to complete a second corporate process. Confidential evidence must not be
posted in a public pull request; arrange private handling for the particular
case if necessary. Neither a self-attestation nor an emailed document is
conclusive proof of authority.

## Authorship and third-party review

The check assesses all relevant authors against the recorded individual or
corporate rights. Preserve authorship through cherry-picks and squashes and
resolve genuinely unlinked identities rather than silently excluding them.
The automated contributor-PR check does not treat an owner, maintainer,
organisation member or bot role as a CLA grant. The owner's direct-push or
explicit override permission does not fabricate coverage. Identify the
actual rights basis for external, automated or imported work.

Review imported or adapted material using the
[third-party procedure](third-party-materials.md), inspect its actual licence
and retain origin and obligation records with the change. Use normal
pull-request review and approval for that acceptance decision. A CLA check
can pass before the import has been reviewed; the maintainer must complete
the actual licence review before merging it. There is no separate per-PR
CLI material-review ledger for ordinary original work.

For an imported change, select **Includes imported or adapted material** in the
pull-request description and identify maintained repository-relative paths in
`Provenance records:`. A current-head maintainer GitHub approval records the
normal review decision. A maintainer may instead explicitly attest the
completed import review with `/cla review imports HEAD_SHA`, including when
the maintainer is the pull-request author. In either case the maintainer
must inspect the licence and obligations. Ordinary original work uses
**Original changes only**. Existing descriptions can keep an unambiguous
`Material origin: original` or `Material origin: imported-or-adapted` line.

When all disclosed imported material is owned by Varinomics, an authorised
Varinomics records custodian who administers the repository can select
**Authorize Varinomics import** under **Labels** on their own pull request.
Each provenance file names its source on a `Repository: https://github.com/Varinomics/…` line.
This action authorises publishing the disclosed material under the receiving
repository's licence and records the import review for the current revision.
The existing provenance files and the recorded decision together document the
import. GitHub clears the label after the checker files the decision under
`owner-import-reviews/v1/` in `contribution-records`. Select the label again
if the commit or disclosed provenance paths change. Third-party material still
requires the ordinary review of its documented rights and obligations.

An erroneous owner import decision remains in the history. Use the existing
invalid-receipt correction procedure with its `owner-import-<run ID>` receipt
identifier to stop relying on it.

## Changes, corrections and exceptions

A recorded corporate-authorisation ending stops automatic reliance on that
coverage for all new merges, including pending pull requests containing older
work. It does not revoke a valid perpetual licence or erase the acceptance
receipt. A pending contribution can use fresh sufficient coverage or, where
appropriate, a narrowly verified exception establishing an actual prior grant
for that exact contribution. Ordinary contributions do not acquire a new
manual-review requirement.

Distinguish this administrative ending from discovery that an acceptance,
identity assertion or rights representation was invalid. An older green
check cannot establish missing rights; correct disputed coverage before
accepting affected work. Preserve the original receipt and linked ending or
correction record rather than rewriting the historical acceptance. Record
an ending when it takes effect; do not promise future expiry timers or infer
per-head submission histories from commit timestamps.

For that ending, append an entry to `online_signing.authority_endings` with
`id`, `receipt_id`, `github_id`, `reason`, `evidence_id`, `evidence_sha256`,
`verified_by` and `verified_at`. The `receipt_id` identifies the corporate
acceptance or later company-authorisation receipt by its `issue-<id>` or
`comment-<id>` identifier.
Use `github_id: null` to end all automatic reliance on that receipt, or a
numeric account ID to end only that author's reliance. Retain the archived
notice or other necessary evidence referenced by the entry. Do not invalidate
or rewrite the original receipt merely to end corporate authority.

Publish the changed control through
`node tools/contribution_coverage.js publish-records --repository OWNER/REPO --ruleset PRODUCT_RULESET_ID --file PATH_TO_CONTROL_JSON`.
The new control generation makes the ending effective for current acceptance
and requires fresh check results; it is not a future-scheduled expiry.
New corporate acceptance or authorisation can supply new coverage only where
it actually grants sufficient current rights. Existing exact-subject
exceptions remain available to establish a prior grant for specific pending
work without constructing a general per-head history.

Only the correction custodian may approve an exception, for an identified
repository, pull request, proposed head and contributor/subject, with the
reason and actual rights basis. Retain the decision, date, actor and necessary
evidence. Demonstrated company ownership, a separate sufficient grant or a
justified noncopyrightable change can support a narrow decision. A temporary
permission is not a substitute for the required continuing rights, and an
exception cannot approve third-party material or waive its obligations.

The custodian's correction tools must make stale coverage unavailable for
the affected acceptance and request fresh checks. An owner override is not
evidence that a missing grant was supplied. Use the repository's administration
tooling for the rare correction or exception; contributors do not need to run it for online
signing or ordinary pull requests.

## Agreement versions and historic work

Published 1.0 and 1.1 agreements remain byte-for-byte unchanged. Version 1.0's
email execution route is not the current online workflow. Version 1.1 remains
repository-specific. Version 1.2 has a new identifier, express cross-project
scope, exact text and acceptance evidence; no signature is silently migrated.
An existing v1.1 acceptance still covers its original Project. Using its
signer's rights in another Project requires an actual sufficient grant, such
as one genuine v1.2 acceptance.

Acceptance grants the relevant rights actually controlled by the accepting
person or named Entity in original Contributions intentionally submitted to
the Projects within the version actually accepted before or after acceptance.
It begins at actual acceptance, or later adoption under v1.2, not at an invented
past signature. Merely publishing this process does not
prove that all existing code can be offered under alternative terms, and it
does not grant another owner's rights in historic or imported material.
Lost or genuinely disputed evidence must be recovered or replaced by a
sufficient grant, never fabricated.
