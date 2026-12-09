# Security policy

## Supported versions

Sampler is a small open source project. Security fixes go into the latest
release and the `main` branch only.

| Version        | Supported |
| -------------- | --------- |
| Latest release | Yes       |
| Older releases | No        |

## Reporting a vulnerability

Please do not open a public issue, pull request or discussion for a security
problem.

Report it privately through GitHub instead:

1. Go to the repository's **Security** tab.
2. Choose **Report a vulnerability**.
3. Describe the problem, the version or commit you tested, and the steps to
   reproduce it. A sample project or audio file that triggers it helps a lot.

Only the maintainer can see the report. You can expect a first reply within
7 days. Once a fix is ready, it is released and the advisory is published,
crediting you unless you would rather stay anonymous.

## Scope

Useful reports include crashes or memory corruption from opening a crafted
project (`.sampler` folder, `project.json`) or audio file (WAV/AIFF), and
problems in the build or release workflow. Builds are unsigned and not
notarized (there is no Apple Developer account), so Gatekeeper warnings on
the DMG are expected and are not a vulnerability.
