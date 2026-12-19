# Security policy

## Supported versions

Security fixes go into the latest release of Biltroy Scope. Get it from
[biltroyaudio.com/scope](https://biltroyaudio.com/scope) or the
[releases page](https://github.com/kevin-jenkins/biltroy-scope/releases/latest).

| Version | Supported |
|---|---|
| Latest 2.x release | Yes |
| Older 2.x releases | No: update to the latest |
| PlugNspectr 1.x | No |

## Reporting a vulnerability

Please don't open a public issue for a security problem. Report it privately in either of
two ways:

- on GitHub, with **Report a vulnerability** on this repository's
  [Security tab](https://github.com/kevin-jenkins/biltroy-scope/security/advisories/new);
- by email to **support@biltroyaudio.com**, with "Security" in the subject line.

Either way, include:

- what the problem is and what an attacker could do with it;
- the Scope version, plugin format, host and OS where you found it;
- steps or a file that reproduce it, if you have them.

We'll confirm we got your report, keep you updated while we work on a fix, and credit
you in the release notes if you'd like.

## Scope

Biltroy Scope runs inside your DAW and doesn't connect to the network except to check for a
newer version. The parts most worth a look are the shared memory the two Scopes use to talk
to each other, the project state Scope saves and loads, the settings file in your user
folder, and how the update check reads the version feed
(`Source/Plugin/ScopeUpdateCheck.h`).
