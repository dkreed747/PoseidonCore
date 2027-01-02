# Security

Poseidon Core is a pre-release prototype. Only `main` gets fixes.

## Report a vulnerability

Report it privately: [open a security advisory](https://github.com/dkreed747/poseidoncore/security/advisories/new).
Do not open a public issue or PR for it.

Say what is affected, how to reproduce it and what an attacker gains. Expect a first answer within
a week.

## Not a vulnerability

A Core takes a command only from a name that its authority file lists, proven with that name's secret
(ADR 0003). With `trust_names: true` in that file, as in the demos, it believes any name, so anyone who
can reach the Core's router can command it. These hold in both cases, by design:

- Anyone may read, and anyone may stop the mission.
- Nothing is encrypted ([#665](https://github.com/dkreed747/poseidoncore/issues/665),
  [#666](https://github.com/dkreed747/poseidoncore/issues/666)), and a reply is not proven to come from the Core.
- Who can hold back a request on its way can deliver it up to a minute late.

Links between robots prove nothing yet. Once robots pass commands on (ADR 0020), anyone who can send on any link of any
robot, a sound modem included, could command every robot: that needs a proof of its own first
([#191](https://github.com/dkreed747/poseidoncore/issues/191)).
