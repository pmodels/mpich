# Security Policy

## Reporting a Vulnerability

Please do not report security vulnerabilities through public GitHub issues, pull
requests, or the discuss@lists.mpich.org and devel@lists.mpich.org mailing lists.

Report them privately in one of these ways:

* GitHub: [open a private vulnerability report](https://github.com/pmodels/mpich/security/advisories/new)
  (preferred)
* Email: tsc@lists.mpich.org, with "SECURITY" in the subject line

Please include, as far as you can:

* the MPICH version or commit, and the output of `mpichversion`
* the platform, network, and process manager or job launcher
* the steps or a small program to reproduce the problem
* the impact: who can exploit it, and what they gain

If you are not sure whether a bug is a security problem, report it privately. We
will move it to a public issue if it is not.

## What to Expect

* We aim to acknowledge a report within 7 days.
* We will tell you whether we accept the report, and keep you informed while we
  work on a fix.
* We aim to release a fix or a mitigation for a confirmed vulnerability within 90
  days. We will agree on the disclosure date with you, and ask that you keep the
  details private until then.
* We publish confirmed vulnerabilities as
  [GitHub security advisories](https://github.com/pmodels/mpich/security/advisories),
  note the fix in `CHANGES`, and credit the reporter unless asked not to.

MPICH is maintained by a small team, so these are goals rather than guarantees.

## Supported Versions

Security fixes go to the `main` branch and to the latest stable release series.
Older series normally do not receive fixes; please upgrade to the latest
[release](https://github.com/pmodels/mpich/releases). Alpha, beta, and release
candidate versions are fixed in the next release.

If you use an MPI library derived from MPICH, or an MPICH package from a vendor or
Linux distribution, please also contact its provider.

## Scope

MPICH is designed to run parallel jobs on systems where the network and the
processes of a job trust each other, such as an HPC cluster. MPICH itself does not
encrypt messages or authenticate the peers that connect to a job. Sites should
restrict access to the cluster network, and should not expose the ports opened by
MPICH processes or `mpiexec` to untrusted networks.

Examples of problems we treat as vulnerabilities:

* a local user can read, modify, or take over another user's job, for example
  through shared memory or temporary files
* a user gains privileges they did not have by using MPICH or its process manager
* the MPICH source repository, build scripts, or release files are compromised

Examples of problems that are normally ordinary bugs, and can be reported as
[public issues](https://github.com/pmodels/mpich/issues):

* a crash or memory error caused by an incorrect MPI program, which affects only the
  user's own job
* a process interfering with other processes in the same job
* the lack of encryption or authentication described above

MPICH releases bundle third-party libraries such as libfabric, UCX, and hwloc.
Please report vulnerabilities in those libraries to their own projects, and let us
know if a bundled copy needs an update.
