# Code signing policy

**Not in effect yet.** The Windows programs are not code-signed for now. This is the policy that will apply once
juce-hotload is accepted by SignPath Foundation: until then, nothing is signed with their certificate.

Free code signing provided by [SignPath.io](https://about.signpath.io/), certificate by
[SignPath Foundation](https://signpath.org/).

## What is signed

The Windows programs in each release's `juce-hotload-<version>-Windows.zip`: `juce-hotload.exe` and
`juce-hotload-helper.exe`. Nothing else is signed with this certificate. Windows shows the publisher as
SignPath Foundation.

They are built from this repository's source only, by GitHub Actions
([`release-windows.yml`](.github/workflows/release-windows.yml)), from the tag of a published release, and sent to
SignPath for signing from there. A build made anywhere else is never signed. The macOS download is signed and
notarized separately, with an Apple Developer ID.

## Team roles

- **Committers and reviewers:** [Jeff Crouse](https://github.com/jeffcrouse)
- **Approvers** (each signing request is approved by hand): [Jeff Crouse](https://github.com/jeffcrouse)

Everyone in these roles signs in to GitHub and SignPath with two-factor authentication.

Changes from other contributors come in as pull requests and are reviewed by a committer before they are merged.

## Privacy

This program will not transfer any information to other networked systems unless specifically requested by the user
or the person installing or operating it.

juce-hotload's controls talk to the app over a connection on your own computer only (`127.0.0.1`), which accepts
requests carrying a per-session token. It doesn't collect usage data or check for updates.

## Reporting a problem

If you think a signed file was not built from this repository, or was signed by mistake, open an
[issue](https://github.com/seethroughlab/juce-hotload/issues), or write to SignPath Foundation through
[signpath.org](https://signpath.org/).
