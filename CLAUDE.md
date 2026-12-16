# PlugNspectr / Biltroy Scope

JUCE 8 plugin pair (and, from 2.0, the single Biltroy Scope plugin) for measuring what a plugin
or chain does to audio. Pre sends a test signal, Post measures it; they share memory.

## Testing

Automated tests carry the proof, so releases don't depend on checking by hand in a DAW. Every
change ships with tests at each level it touches. The suites are doctest executables in
`tools/tests`, built by the `tools/render-harness` CMake project. They run in CI on every PR
and in the pre-push hook. `tools/tests/README.md` explains how to run and add them.

- **Unit:** each new measurement, generator or rule, checked against closed-form references,
  with its edge cases (sample rates, block sizes, silence, clipping) and error paths. Use the
  injection seams (`inject*Block()`, `setTestCmdBlock()`) instead of a DAW or real shared
  memory. `PnsTests` covers Post, `PnsTestsPre` covers Pre.
- **UI:** each tab or control gets tests through the real editor in `PnsTestsUi`. Cover what it
  shows, how it responds, and that its settings survive save and reopen. Measurement logic stays
  out of editor code, so it's covered by unit tests.
- **Integration**, where parts meet: Pre and Post over shared memory (ABI, versioning, role
  handoff), saved state across versions, and the processor run end to end on rendered audio.
- **A test must fail without the change.** For a bug fix, write the failing test first. For a
  guard or threshold, show in the PR that removing it fails a test.
- **Manual checks are the exception.** Keep one only for what can't run automatically (a real
  host's behaviour, a listening judgement). Name it in the PR with the reason it can't be
  automated, and file an issue if it could be automated later. A missing manual check never
  blocks a merge; it goes on the release's DAW pass.

## Working rules

- Every change reaches `main` through a PR with a `pr-review:review-pr` review (Linus and
  Munger). Merge it once the review is posted, every finding is fixed or proofed closed, and CI
  is green. Don't wait on Kevin unless there's an open finding, failing tests, or a decision
  that is his. Never enable auto-merge.
- Commits and PRs reference the backlog issue: `Part of kevin-jenkins/biltroy-bench-backlog#N`.
- Keep the shipped 1.x Pre/Post class IDs and names unchanged; `packaging/make-release.ps1`
  checks them.
- Worktrees go in `.claude\worktrees\<name>`. Scratch output stays out of the repo.
