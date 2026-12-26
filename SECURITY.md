# Security

Fixes go to `main` and to the next release. An older release gets none, so update to the newest one.

## Report a vulnerability

Report it privately: [open a security advisory](https://github.com/dkreed747/poseidoncore/security/advisories/new).
Do not open a public issue or PR for it.

Say what is affected, how to reproduce it and what an attacker gains. Expect a first answer within
a week.

## Not a vulnerability

The Zenoh API has no authentication or encryption yet. The authority file says who may command, and
a Core believes the name a client gives. So anyone who can reach a Core's router can command that
Core. Once robots pass commands on (ADR 0020), anyone who can send on any link of any
robot, a sound modem included, can command every robot. Run it on a trusted network only.
Signing is tracked in
[#56](https://github.com/dkreed747/poseidoncore/issues/56).
