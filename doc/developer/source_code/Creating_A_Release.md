# Creating A Release

Creating the release has the following steps:

## Check the Release Status

See the page <https://github.com/pmodels/mpich/milestones> for the
relevant release to ensure that all pending bugs have been fixed.

## Ensure that all testing has been performed

This includes both the results of the nightly tests and the special
tests that are used to check that common configuration options continue
to work and that the coding standards have been followed.

TODO: There was a comprehensive checklist of the prerequisites for a
release. That needs to be placed here. Recent releases have not checked
this list. What follows is a partial list

Check all tests. This includes

1.  The major test suites (MPICH, C++, Intel)
2.  The special tests (See
    [1](../testing/Testing_MPICH.md#running-the-special-tests)
    ); these are important for testing that various options and compiler
    choices work
3.  The "random" tests in the nightly test should not indicate any
    problems; these are used to test correct handling of the configure
    options
4.  Ensure that the Debugger interface works; `(configure mpich with
    --enable-debuginfo; make src/mpi/debugger/tvtest)` can be used as a
    start; a check with `totalview` should also be performed (e.g.:
    "totalview mpiexec -a -n 4 src/mpi/debugger/tvtest" and make sure
    that message queue status works fine)
5.  Ensure that there are no performance artifacts, both for
    point-to-point and collective operations.

## Update all necessary files and commit them to the release branch

Releases are made from a release branch, e.g. `5.1.x`. Alpha releases are
made from `main`, before the release branch is created.

  - **Update the version number in `maint/version.m4`**. Note: don't
    update the release date, as it will be automatically replaced during
    tarball generation.
  - **\[FIRST BETA RELEASE OF A NEW SERIES ONLY\]** Fork a new `a.b.x`
    branch from `main`, and on that branch set the ABI
    **`current:revision:age`** string, in the `# Release so version:` line
    of **`maint/version.m4`**, to that of the GA release, `a.b.0`. Increase
    the first and last numbers of the previous series by one, and set the
    middle number to 0, e.g. from `18:2:6` in 5.0.2 to `19:0:7` for 5.1.0.
  - **\[STABLE RELEASE ONLY\]** Update the ABI
    **`current:revision:age`** string in the same line. We assume no
    interface changes within a release branch, so increase the middle
    number by one, e.g. from `18:2:6` in 5.0.2 to `18:3:6` in 5.0.3. The GA
    release, `a.b.0`, already has the right value from the first beta
    release.
  - Update the `CHANGES` file. You can find the commits that went in by
    going through the git log information.
  - Update the `README.md` if necessary.

The ABI string of the stable release is in a comment line in
`maint/version.m4`, which is `0:0:0` on `main`:

```
# Release so version: 19:0:7
```

`maint/release.pl` puts it in the tarballs of a stable release. Don't
change `libmpi_so_version_m4` itself. It is always `0:0:0` in git, and
`release.pl` aborts otherwise. Pre-releases (alpha, beta and rc) and builds
from git keep `0:0:0` to avoid getting accidentally linked in place of
stable libraries. To test a build in place of an installed `libmpi.so.12`,
use the tarball of a stable release, or change `libmpi_so_version_m4`
locally.

`maint/version.m4` also has the prefix of the release tags, in a comment
line that the release workflow requires:

```
# Release tag prefix: v
```

## Push the release tag

Pushing a release tag starts the
[release workflow](https://github.com/pmodels/mpich/actions/workflows/release.yml),
`.github/workflows/release.yml`. It builds the tarballs with
`maint/release.pl`, signs their build provenance, and creates a draft
release on GitHub.

The tag has to be the release tag prefix followed by the version, both
from `maint/version.m4`, or the workflow fails. For example, the tag for
version `X.Y.Z` is `vX.Y.Z`:

```
git tag -a -m "MPICH X.Y.Z" vX.Y.Z
git push origin vX.Y.Z
```

GitHub uses the workflow file from the tagged commit, so a release branch
needs its own copy of the workflow.

To check that the tarballs build before pushing a tag, do a dry run. It
does not sign anything or create a release, and it does not check the tag.
The tarballs are in the `tarballs` artifact of the workflow run. `--ref` is
the branch to build:

```
gh workflow run release.yml -R pmodels/mpich --ref 5.1.x
```

## Test the draft release

Only people with write access to the repository can see the draft release.
Download the tarballs and the provenance file from it:

```
gh release download vX.Y.Z -R pmodels/mpich
```

  - Check the signature of each tarball:

```
gh attestation verify mpich-X.Y.Z.tar.gz -R pmodels/mpich
```

  - Build and install the mpich tarball. A stable release installs
    `libmpi.so.12`, and a pre-release installs `libmpi.so.0`.
  - Run the tests in the build directory:

```
make testing
```

If there is a problem, delete the draft release and the tag, fix the
release branch, and push the tag again. The workflow fails if there still
is a draft for the tag. Never move or reuse a tag once its release has been
published.

## Publish the draft release

Add the release notes to the draft on the
[releases page](https://github.com/pmodels/mpich/releases) and publish it.

  - Anything other than `vX.Y.Z` is already marked as a pre-release.
  - Don't set a release from an older branch as the latest release.

## Aurora releases

Aurora releases are made from the `aurora_test` branch in the same way,
with these differences:

  - The release tag prefix is `aurora-`, and the version ends with the
    date. For example, the tag for version `5.0.2.20261203` is
    `aurora-5.0.2.20261203`.
  - The ABI string has to be updated as for a stable release.
  - Only the mpich tarball is released, and the release is always marked as
    a pre-release.

## Build the tarballs locally

This is only needed to test changes to `maint/release.pl`, or if the
release workflow does not work.

  - Install latex and the tool for the man pages, which is
    [asciidoctor](https://asciidoctor.org/), or
    [doctext](https://wgropp.cs.illinois.edu/projects/software/sowing/)
    for 5.0.x and earlier. Without them, `release.pl` only prints a warning
    and skips the documentation.
  - Use the autotools versions listed in `.github/workflows/release.yml`.
    Different versions may change the ABI by accident.
  - Run `release.pl` from the branch to build, in an empty directory. It
    takes the version and the ABI string from `maint/version.m4`:

```
path/to/mpich/maint/release.pl --git-repo=path/to/mpich --branch=5.1.x
```

## Update MPICH website

The static assets for the MPICH website are stored in
<https://git.cels.anl.gov/pmodels/mpich-www>. It is recommended you
clone the repo locally and add your changes. Once done, you can login to
the CELS GCE environment and update the copy served by the website. The
following assume the repo as working directory.

  - Create directory for tarballs


```
mkdir downloads/X.Y.Z
```

  - Copy release tarballs (mpich, hydra, libpmi, mpich-fortran,
    mpich-testsuite) into new directory. There is no mpich-fortran tarball
    before 5.1. E.g.,


```
cp -v path/to/{mpich,hydra,libpmi,mpich-fortran,mpich-testsuite}-X.Y.Z.tar.gz downloads/X.Y.Z/
```

  - Copy a shortlog containing changes since the last stable release.
    Shortlog can be generated with, e.g.,

```
git log --no-merges --format=reference --date=short v4.2.3..v4.3.0 > shortlog
```

  - For full release update documentation as well: README.md,
    installguide.pdf, userguide.pdf (with `mpich-[version]-` prefix)


```
mkdir ~/sandbox-X.Y.Z && cd ~/sandbox-X.Y.Z
tar zxvf $REPO/downloads/X.Y.Z/mpich-X.Y.Z.tar.gz
cp ./mpich-X.Y.Z/README.md  $REPO/downloads/X.Y.Z/mpich-X.Y.Z-README.md
cp ./mpich-X.Y.Z/doc/installguide/install.pdf  $REPO/downloads/X.Y.Z/mpich-X.Y.Z-installguide.pdf
cp ./mpich-X.Y.Z/doc/userguide/user.pdf  $REPO/downloads/X.Y.Z/mpich-X.Y.Z-userguide.pdf
```

  - Update git remote


```
git add downloads/X.Y.Z/*
git commit
```

  - Update the server copy

```
ssh homes-gce
umask 0002
cd /nfs/pub_html/gce/projects/mpich
git pull
```

  - Update website to reflect new release: downloads page, main page,
    and new page: <https://www.mpich.org/wp-admin/>
      - Create a new announcement post (in Left Box, News & Events).
      - Change the version number in "Settings -\> MPICH Release (at
        bottom of the left)"
  - Also for full release - update the online Manpages. Change the
    "latest" symlink to point to the new version.

```
cp -rf ~/sandbox-X.Y.Z/mpich-X.Y.Z/www $REPO/docs/vX.Y.Z
cd $REPO/docs
rm -f latest
ln -sf vX.Y.Z latest
chgrp -h mpi latest
```

  - Update links at <https://www.mpich.org/documentation/manpages/>

## Mark the milestone complete on GitHub

  - If there are any pending issues, move them to the next release.

## Update any package managers we're responsible for

At the moment, this is just Homebrew. To do this, you need to:

  - Fork the [original](https://github.com/Homebrew/homebrew-core) on github to
    get your own version
  - In the repo directory, run `brew bump-formula-pr --version <version> mpich`
    - This makes the changes and opens the PR for you

## Send out the release announcement to announce@lists.mpich.org and party\! Yay\!
