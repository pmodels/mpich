#! /usr/bin/env perl
##
## Copyright (C) by Argonne National Laboratory
## SPDX-License-Identifier: Apache-2.0
##

use strict;
use warnings;

use Cwd qw( cwd getcwd realpath );
use Getopt::Long;
use File::Temp qw( tempdir );

my $arg = 0;
my $branch = "";
my $version = "";
my $append_commit_id;
my $root = cwd();
my $with_autoconf = "";
my $with_automake = "";
my $git_repo = "";

my $logfile = "release.log";

sub usage
{
    print "Usage: $0 [OPTIONS]\n\n";
    print "OPTIONS:\n";

    print "\t--git-repo           path to root of the git repository (required)\n";
    print "\t--branch             git branch to be packaged (required)\n";
    print "\t--version            version in the tarball names (default: from maint/version.m4)\n";
    print "\t--append-commit-id   append git commit description (optional)\n";

    print "\n";

    exit 1;
}

sub check_package
{
    my $pack = shift;

    print "===> Checking for package $pack... ";
    if ($with_autoconf and ($pack eq "autoconf")) {
        # the user specified a dir where autoconf can be found
        if (not -x "$with_autoconf/$pack") {
            print "not found\n";
            return 0;
        }
    }
    if ($with_automake and ($pack eq "automake")) {
        # the user specified a dir where automake can be found
        if (not -x "$with_automake/$pack") {
            print "not found\n";
            return 0;
        }
    }
    else {
        if (`which $pack` eq "") {
            print "not found\n";
            return 0;
        }
    }
    print "done\n";
    return 1;
}

sub check_autotools_version
{
    my $tool = shift;
    my $req_ver = shift;
    my $curr_ver;

    $curr_ver = `$tool --version | head -1 | cut -f4 -d' ' | xargs echo -n`;
    if ("$curr_ver" lt "$req_ver") {
	print("\tERROR: $tool version $curr_ver too old (>=$req_ver) required\n\n");
	exit;
    }
}

# will also chdir to the top level of the git repository
sub check_git_repo {
    my $repo_path = shift;

    print "===> chdir to $repo_path\n";
    chdir $repo_path;

    print "===> Checking git repository sanity... ";
    unless (`git rev-parse --is-inside-work-tree 2> /dev/null` eq "true\n") {
        print "ERROR: $repo_path is not a git repository\n";
        exit 1;
    }
    # I'm not strictly sure that this is true, but it's not too burdensome right
    # now to restrict it to complete (non-bare repositories).
    unless (`git rev-parse --is-bare-repository 2> /dev/null` eq "false\n") {
        print "ERROR: $repo_path is a *bare* repository (need working tree)\n";
        exit 1;
    }

    # last sanity check
    unless (-e "maint/extracterrmsgs") {
        print "ERROR: does not appear to be a valid MPICH repository\n" .
              "(missing maint/extracterrmsgs)\n";
        exit 1;
    }

    print "done\n";
}


sub run_cmd
{
    my $cmd = shift;

    #print("===> running cmd=|$cmd| from ".getcwd()."\n");
    system("$cmd >> $root/$logfile 2>&1");
    if ($?) {
        die "unable to execute ($cmd), \$?=$?.  Stopped";
    }
}

# Like run_cmd, but a failure is not fatal (e.g. the first latex passes)
sub try_cmd
{
    my $cmd = shift;

    system("$cmd >> $root/$logfile 2>&1");
}

# Remove build leftovers (autoconf backups, autom4te caches, Python byte
# code) from a package directory in the current directory, then tar it up
# and copy the tarball to $root. The docs build and each "autogen.sh -do=..." run after
# the main cleanup, so do this right before creating each tarball.
sub make_tarball
{
    my $name = shift;

    run_cmd("find $name \\( -name autom4te.cache -o -name __pycache__ \\) -prune -exec rm -rf {} +");
    run_cmd("find $name -name '*~' -type f -delete");
    run_cmd("tar -czvf $name.tar.gz $name");
    run_cmd("cp -a $name.tar.gz ${root}/");
}

# Create the doc directly instead of running full configure
sub make_doc
{
    my ($srcdir, $mpich_version, $has_asciidoctor, $has_latex) = @_;

    if ($has_asciidoctor) {
        print("===> Creating man pages and HTML documentation... ");
        # [source dir, file listing the pages, list variable, man dir, html dir]
        my @doc_sets = (
            [".", "doc/Makefile.mk", "doc3_src", "man/man3", "www/www3"],
            ["src/pm/hydra", "Makefile.am", "doc1_src", "man/man1", "www/www1"],
            ["src/binding/fortran", "Makefile.am", "doc3_src",
             "src/binding/fortran/man/man3", "www/www3"],
        );
        foreach my $s (@doc_sets) {
            my ($dir, $listfile, $var, $mandir, $htmldir) = @$s;
            my @src = map { "$srcdir/$dir/$_" } get_doc_src("$srcdir/$dir", $listfile, $var);
            run_asciidoctor("manpage", $mandir, @src);
            run_asciidoctor("html5", $htmldir, @src);
        }
        run_cmd("$srcdir/maint/alias_mancnst -srcdir=$srcdir");
        run_cmd("$srcdir/maint/createhtmlindex -wwwroot=. -srcdir=$srcdir");
        run_cmd("cp -a man www $srcdir");
        # the Fortran binding installs its own man pages
        run_cmd("cp -a src/binding/fortran/man $srcdir/src/binding/fortran");
        print("done\n");
    }

    if ($has_latex) {
        print("===> Creating PDF documentation... ");
        foreach my $doc ("doc/userguide/user", "doc/installguide/install") {
            my ($dir, $name) = ($doc =~ m{(.*)/(\w+)$});
            run_cmd("mkdir -p $dir");
            open(my $in, "<", "$srcdir/$doc.tex.vin") or die "Can't open $srcdir/$doc.tex.vin\n";
            open(my $out, ">", "$doc.tex") or die "Can't create $doc.tex\n";
            while (<$in>) {
                s/%MPICH_VERSION%/$mpich_version/g;
                print $out $_;
            }
            close($in);
            close($out);
            my $env = "cd $dir && TEXINPUTS='.:$srcdir/$dir:' BIBINPUTS='.:$srcdir/$dir:'";
            my $latex = "$env latex -interaction=nonstopmode $name.tex";
            try_cmd($latex);
            try_cmd("$env bibtex $name") if -e "$srcdir/$doc.bib";
            try_cmd($latex);
            run_cmd($latex);
            run_cmd("$env dvipdfm $name.dvi");
            run_cmd("cp -a $doc.pdf $srcdir/$dir");
        }
        print("done\n");
    }
}

# Return the .adoc files that the "$var =" and "$var +=" lines of a Makefile
# list, following its includes; paths are relative to $dir
sub get_doc_src
{
    my ($dir, $file, $var) = @_;
    my @src;

    open(my $in, "<", "$dir/$file") or die "Can't open $dir/$file\n";
    my $text = do { local $/; <$in> };
    close($in);
    $text =~ s/\\\n/ /g;
    foreach my $line (split /\n/, $text) {
        if ($line =~ /^include\s+\$\((?:top_)?srcdir\)\/(\S+)/) {
            push @src, get_doc_src($dir, $1, $var);
        }
        elsif ($line =~ /^$var\s*\+?=(.*)/) {
            push @src, grep { /\.adoc$/ } split(/\s+/, $1);
        }
    }
    return @src;
}

# Run asciidoctor in batches for efficiency
sub run_asciidoctor
{
    my ($backend, $outdir, @src) = @_;

    run_cmd("mkdir -p $outdir");
    while (my @batch = splice(@src, 0, 200)) {
        run_cmd("asciidoctor -b $backend -D $outdir @batch");
    }
}

GetOptions(
    "branch=s" => \$branch,
    "version=s" => \$version,
    "append-commit-id!" => \$append_commit_id,
    "with-autoconf" => \$with_autoconf,
    "with-automake" => \$with_automake,
    "git-repo=s" => \$git_repo,
    "help"     => \&usage,

    # old deprecated args, retained with usage() to help catch non-updated cron
    # jobs and other stale scripts/users
    "append-svnrev!" => sub {usage();},
) or die "unable to parse options, stopped";

if (scalar(@ARGV) != 0) {
    usage();
}

if (!$branch) {
    usage();
}

my $has_asciidoctor = check_package("asciidoctor");
my $has_git = check_package("git");
my $has_latex = check_package("latex");
my $has_autoconf = check_package("autoconf");
my $has_automake = check_package("automake");
if (!$has_git || !$has_autoconf || !$has_automake) {
    die "\tFATAL: git, autoconf, and automake are required.\n";
}
if (!$has_asciidoctor) {
    print("\tWARNING: asciidoctor not found. Man pages and HTML documentation\n");
    print("\t         will be skipped in the release package.\n\n");
}
if (!$has_latex) {
    print("\tWARNING: latex not found. PDF and ROMIO documentation will be\n");
    print("\t         skipped in the release package.\n\n");
}
print("\n");

## NOTE: Different autotools versions may result in accidental ABI changes.
## For flexibility, we no longer enforce the check for specific versions of
## autoconf and libtool. We do require a minimum version of automake so tarballs
## contain up-to-date config.guess files. Always double check using the ABI
## compatibility tool before the final release.
check_autotools_version("automake", "1.16.5");

my $tdir = tempdir(CLEANUP => 1);
my $local_git_clone = "${tdir}/mpich-clone";


# clone git repo
print("===> Cloning git repo... ");
run_cmd("git clone --recursive -b ${branch} ${git_repo} ${local_git_clone}");
print("done\n");

# chdirs to $local_git_clone if valid
check_git_repo($local_git_clone);
print("\n");

my $current_ver = `git show ${branch}:maint/version.m4 | grep MPICH_VERSION_m4 | \
                   sed -e 's/^.*\\[MPICH_VERSION_m4\\],\\[\\(.*\\)\\].*/\\1/g'`;
chomp $current_ver;
$version = $current_ver if !$version;

my $changes_ver = `git show ${branch}:CHANGES | grep -m 1 "Changes in" | \
                   awk '{print \$3}'`;
if ("$changes_ver" ne "$current_ver\n") {
    print("\tWARNING: CHANGES/version does not match maint/version.m4\n\n");
}

if ($append_commit_id) {
    my $desc = `git describe --always ${branch}`;
    chomp $desc;
    $version .= "-${desc}";
}

my $expdir = "${tdir}/mpich-${version}";

# Clean up the log file
system("rm -f ${root}/$logfile");

# Check out the appropriate branch
print("===> Exporting code from git... ");
run_cmd("rm -rf ${expdir}");
run_cmd("mkdir -p ${expdir}");
run_cmd("git archive ${branch} --prefix='mpich-${version}/' | tar -x -C $tdir");
run_cmd("git submodule foreach --recursive \'git archive HEAD --prefix='' | tar -x -C `echo \${toplevel}/\${path} | sed -e s/clone/${version}/`'");
print("done\n");

print("===> Create release date and version information... ");
chdir($expdir);

my $date = `date`;
chomp $date;
system(qq(perl -p -i -e 's/\\[MPICH_RELEASE_DATE_m4\\],\\[unreleased development copy\\]/[MPICH_RELEASE_DATE_m4],[$date]/g' ./maint/version.m4));

my $version_m4 = `cat maint/version.m4`;
if ($version_m4 !~ /^m4_define\(\[libmpi_so_version_m4\],\[0:0:0\]\)/m) {
    die "\tFATAL: libmpi_so_version_m4 in maint/version.m4 must be 0:0:0\n";
}
# Pre-releases keep 0:0:0, so they won't be linked in place of a stable library
if ($current_ver !~ /(a|b|rc)\d+$/ && $version_m4 =~ /^# Release so version: *([\d:]+)/m) {
    my $so_version = $1;
    system(qq(perl -p -i -e 's/\\[libmpi_so_version_m4\\],\\[0:0:0\\]/[libmpi_so_version_m4],[$so_version]/g' ./maint/version.m4));
}
# the main version.m4 file will be copied to hydra's version.m4, including the
# above modifications
print("done\n");

# Create configure
print("===> Creating configure in the main codebase... ");
chdir($expdir);
{
    my $cmd = "./autogen.sh --with-doc";
    $cmd .= " --with-autoconf=$with_autoconf" if $with_autoconf;
    $cmd .= " --with-automake=$with_automake" if $with_automake;
    run_cmd($cmd);
}
print("done\n");

# Disable unnecessary tests in the release tarball
print("===> Disabling unnecessary tests in the main codebase... ");
chdir($expdir);
run_cmd(q{perl -p -i -e 's/^\@perfdir\@/#\@perfdir\@/' test/mpi/testlist.in});
run_cmd(q{perl -p -i -e 's/^\@ftdir\@/#\@ftdir\@/' test/mpi/testlist.in});
run_cmd("perl -p -i -e 's/^large_message /#large_message /' test/mpi/pt2pt/testlist");
run_cmd("perl -p -i -e 's/^large_count /#large_count /' test/mpi/datatype/testlist");
print("done\n");

# Remove unnecessary files
print("===> Removing unnecessary files in the main codebase... ");
chdir($expdir);
run_cmd("rm -rf maint/config.log maint/config.status unusederr.txt");
print("done\n");

# Get docs
if ($has_asciidoctor || $has_latex) {
    run_cmd("mkdir ${expdir}-build");
    chdir("${expdir}-build");
    make_doc($expdir, $current_ver, $has_asciidoctor, $has_latex);
}

if ($has_latex) {
    print("===> Creating ROMIO docs... ");
    chdir("${expdir}/src/mpi/romio/doc");
    run_cmd("make");
    run_cmd("rm -f users-guide.blg users-guide.toc users-guide.aux users-guide.bbl users-guide.log users-guide.dvi");
    print("done\n");
}

# Create the main tarball
print("===> Creating the final mpich tarball... ");
chdir("${tdir}");
make_tarball("mpich-${version}");
print("done\n");

# Create the hydra tarball
print("===> Creating the final hydra tarball... ");
chdir("${expdir}");
run_cmd("./autogen.sh -do=hydra");
chdir("${tdir}");
run_cmd("cp -a ${expdir}/src/pm/hydra hydra-${version}");
make_tarball("hydra-${version}");
print("done\n");

# Create the pmi tarball
print("===> Creating the final libpmi tarball... ");
chdir("${expdir}");
run_cmd("./autogen.sh -do=pmi");
chdir("${tdir}");
run_cmd("cp -a ${expdir}/src/pmi libpmi-${version}");
make_tarball("libpmi-${version}");
print("done\n");

# Create the fortran tarball
print("===> Creating the final mpich-fortran tarball... ");
chdir("${expdir}");
run_cmd("./autogen.sh -do=fortran");
chdir("${tdir}");
run_cmd("cp -a ${expdir}/src/binding/fortran mpich-fortran-${version}");
make_tarball("mpich-fortran-${version}");
print("done\n");

# Create the testsuite tarball
print("===> Creating the final mpich-testsuite tarball... ");
chdir("${expdir}");
run_cmd("./autogen.sh -do=test");
chdir("${tdir}");
my $target = "mpich-testsuite-$version";
run_cmd("cp -a ${expdir}/test/mpi $target");
make_tarball($target);
print("done\n\n");

# make sure we are outside of the tempdir so that the CLEANUP logic can run
chdir("${tdir}/..");
