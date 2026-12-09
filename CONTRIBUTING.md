# Contributing

This policy governs inbound contributions to this source snapshot. It applies to
contributions accepted after publication. It does not itself grant rights in
local build outputs, in the SDK, in tools or in any game content.

This repository distributes project source code, documentation and project
branding assets. It contains no proprietary game files, extracted assets,
generated guest code, SDK payloads or precompiled executable binaries.
Distribution of locally built executables requires separate consideration of
applicable GPL obligations, third-party dependencies and proprietary game
content. This project's licence grants no additional rights over third-party or
proprietary material.

## Licensing of contributions

Contribute project-owned changes under the licence stated for the affected
work. The default for new original project code is GPL-3.0-only, to the extent
rights subsist; upstream code remains subject to its original terms.
Contributions do not transfer copyright.

Sign off commits under the [Developer Certificate of Origin 1.1](https://developercertificate.org/)
using `git commit -s`. A sign-off applies to the contribution being made; it
does not establish rights to older material, and it does not substitute for
the maintainer's recorded rights basis for the existing tree.

## Provenance requirements

For any imported or adapted work, include:

- the upstream project, exact revision and file;
- the applicable licence and notices, reproduced in the pull request;
- a description of your changes.

If code was written to a hardware or runtime interface, identify the
specification, observed behaviour, or other source you used. Distinguish
copied or translated implementation from names, addresses, register and
format constants and other compatibility observations.

If a change is a rewrite of existing material, say so plainly and name the
material and the sources it was written from. A rewrite performed with access
to the original is not a clean-room or independently created implementation
and must not be described as one.

Do not submit copied material of unknown origin.

## AI-assisted contributions

This project itself was developed from scratch under maintainer direction with
AI-assisted guidance, implementation and correction, and that development
history is disclosed publicly. Contributions are held to the same standard.

If a contribution was drafted or generated with AI assistance, say so in the
pull request, name the tool, and confirm that you have reviewed and edited the
output, that you are willing to have it published under the project's licence,
and that the terms of the tool you used do not prevent that. A commit sign-off
is made by you, the human contributor; it is not made by a tool.

Do not submit unreviewed model output, and do not submit material whose
provenance, licence basis or tool terms you cannot state. Contributions whose
provenance cannot be stated may be rejected.

## Prohibited submissions

Do not submit:

- original game files, extracted assets or generated guest code;
- translated or recompiled guest implementations, or guest-derived expressive
  fragments;
- shader dumps, captures, diagnostic traces, binaries or private optimisation
  sources;
- local SDK checkouts, build outputs, controller mapping databases or
  personal configuration;
- credentials, personal paths or other private local state.

A maintainer should check the affected provenance and notices before merging
third-party or game-interface changes. Contributions whose provenance cannot
be stated may be rejected.

## Reporting

Report reproducible defects with the steps, the observed result and the
expected result. Do not attach captured game content, traces or generated
code to a report; describe them instead and keep them local.

## Scope

This policy governs inbound contributions to the published source snapshot.
It does not itself grant rights in local build outputs, in the SDK, in tools or
in any game content. This repository distributes project source code,
documentation and project branding assets, and contains no proprietary game
files, extracted assets, generated guest code, SDK payloads or precompiled
executable binaries. Distribution of locally built executables requires
separate consideration of applicable GPL obligations, third-party dependencies
and proprietary game content. This project's licence grants no additional rights
over third-party or proprietary material.
