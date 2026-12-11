#!/usr/bin/env python3
"""Package an exact Fabric revision and reconcile its build and endurance evidence."""

import argparse
from contextlib import closing
import csv
import gzip
import json
import os
from pathlib import Path, PurePosixPath
import platform
import re
import shlex
import shutil
import subprocess
import sys
import tarfile
import tempfile
import xml.etree.ElementTree as ET

from baseline import ROOT, digest
from soak import REQUIRED_SECONDS, deployment_contract, revision, sha

sys.path.insert(0, str(ROOT / "tests/hil"))
from qualify import read_json, require, write_report

SDK_ARCHIVE = "xlink-sdk.tar.gz"
SOURCE_ARCHIVE = "xlink-source.tar.gz"
REPORT = "rebuild.json"
PACKAGE = "package.json"
CAMPAIGN = "qualification/xlink_fabric_campaign"
BUILT_CAMPAIGN = "tests/xlink_fabric_campaign"
DEPLOYED = "qualification/deployed"
REFERENCE_WORKLOAD = "examples/fabric/deployed"
MANIFEST = "deployment/manifest.json"
LOCK = "deployment/deployment.lock"
NATIVE_REPORT = "ctest.xml"
NATIVE_REQUIRED = {"integration.installed-sdk", "contract.fabric_ipc", "contract.fabric_lifecycle",
                   "contract.fabric_configuration", "contract.fabric_configuration_linux", "contract.fabric_evidence",
                   "integration.fabric-compiler", "integration.fabric-control", "integration.fabric-evidence",
                   "integration.fabric-ipc-threads", "qualification.fabric-fault-campaign", "qualification.fabric-hil",
                   "qualification.deployed-workload", "qualification.physical-review", "qualification.resource-ledger"}


def git(*args):
    return subprocess.check_output(["git", "-C", ROOT, *args])


def exact_commit(value):
    require(revision(value), "expected a full nonzero Git revision")
    require(git("rev-parse", "--verify", f"{value}^{{commit}}").decode().strip() == value,
            "revision does not identify the exact commit")
    tree = git("rev-parse", f"{value}^{{tree}}").decode().strip()
    epoch = int(git("show", "-s", "--format=%ct", value))
    return tree, epoch


def relative_path(name):
    path = PurePosixPath(name)
    require(name == path.as_posix() and not path.is_absolute() and
            path.parts and ".." not in path.parts and "\\" not in name,
            f"invalid relative path {name!r}")
    return path


def inventory(directory):
    files = {}
    for item in sorted(directory.rglob("*")):
        require(not item.is_symlink() and (item.is_dir() or item.is_file()),
                f"unexpected object in {directory.name}: {item.name}")
        if item.is_file():
            name = relative_path(item.relative_to(directory).as_posix()).as_posix()
            files[name] = digest(item)
    return files


def extract(archive, destination):
    """Extract regular files and directories to a fresh private directory."""
    destination.mkdir()
    seen = set()
    with tarfile.open(archive, "r:*") as source:
        for entry in source:
            relative = relative_path(entry.name)
            require(relative not in seen, f"archive repeats {entry.name}")
            seen.add(relative)
            path = destination.joinpath(*relative.parts)
            if entry.isdir():
                path.mkdir(parents=True, exist_ok=True)
            else:
                require(entry.isfile(), f"unsupported archive object {entry.name}")
                path.parent.mkdir(parents=True, exist_ok=True)
                with closing(source.extractfile(entry)) as contents, path.open("xb") as out:
                    shutil.copyfileobj(contents, out)
                path.chmod(0o755 if entry.mode & 0o111 else 0o644)


def package_tar(source, files, archive, epoch):
    """Write sorted files with stable ownership, permissions and timestamps."""
    with archive.open("xb") as raw, gzip.GzipFile(filename="", fileobj=raw, mode="wb", mtime=0) as gzip_file:
        with tarfile.open(fileobj=gzip_file, mode="w", format=tarfile.PAX_FORMAT) as output:
            for name in sorted(files):
                path = source / name
                entry = tarfile.TarInfo(name)
                stat = path.stat()
                entry.size = stat.st_size
                entry.mode = 0o755 if stat.st_mode & 0o111 else 0o644
                entry.mtime = epoch
                with path.open("rb") as contents:
                    output.addfile(entry, contents)


def source_archive(commit, path):
    with path.open("xb") as raw, gzip.GzipFile(filename="", fileobj=raw, mode="wb", mtime=0) as out:
        with subprocess.Popen(["git", "-C", ROOT, "-c", "tar.umask=0022", "archive", "--format=tar", commit],
                              stdout=subprocess.PIPE) as process:
            with process.stdout:
                shutil.copyfileobj(process.stdout, out)
            status = process.wait(timeout=60)
    require(status == 0, "git archive failed")


def tool(name):
    path = shutil.which(name)
    require(path, f"missing build tool {name!r}")
    path = Path(path).absolute()
    version = subprocess.check_output([path, "--version"], text=True, timeout=20).splitlines()[0]
    return path, {"version": version, "sha256": digest(path)}


def build_env(epoch, cc, cxx):
    removed = {"CFLAGS", "CXXFLAGS", "CPPFLAGS", "LDFLAGS", "DESTDIR", "CMAKE_GENERATOR",
               "CMAKE_TOOLCHAIN_FILE", "CMAKE_PREFIX_PATH", "CMAKE_BUILD_PARALLEL_LEVEL"}
    env = {key: value for key, value in os.environ.items() if key not in removed}
    env.update(CC=str(cc), CXX=str(cxx), LC_ALL="C", TZ="UTC", PYTHONHASHSEED="0",
               SOURCE_DATE_EPOCH=str(epoch))
    return env


def run(args, source, env, log):
    subprocess.run(args, cwd=source, env=env, stdout=log, stderr=subprocess.STDOUT, check=True, timeout=900)


def verify_deployment(source, directory, env=None, log=None):
    command = [sys.executable, source / "tools/config/verify_deployment.py", directory]
    if log is not None:
        run(command, source, env, log)
    else:
        completed = subprocess.run(command, cwd=source, env=env, capture_output=True, text=True, timeout=60)
        require(completed.returncode == 0, f"compiled deployment verification failed: {completed.stderr.strip()}")
    manifest = read_json(directory / "manifest.json")
    lock = read_json(directory / "deployment.lock")
    plan = read_json(directory / "qualification/plan.json")
    require(type(manifest["format"]) is int and manifest["format"] == 3 and
            manifest["system_ir_sha256"] == lock["system_ir_sha256"] == plan["system_ir_sha256"] and
            digest(directory / "system-ir.json") == lock["system_ir_sha256"],
            "Fabric deployment IR or qualification plan identity differs")
    seconds = plan["soak"]["required_seconds"]
    require(type(seconds) is int and seconds >= REQUIRED_SECONDS, "the continuous soak gate requires 72 hours")
    return manifest, seconds


def sdk_version(payload):
    version_file = payload / "sdk/lib/cmake/XLink/XLinkConfigVersion.cmake"
    settings = version_file.read_text(encoding="utf-8")
    version = re.search(r'^set\(PACKAGE_VERSION "([0-9]+(?:\.[0-9]+){1,3})"\)$', settings, re.MULTILINE)
    require(version, "installed SDK version is missing")
    return version[1]


def build_workers(source, root, payload, manifest, options, paths, env, log):
    workload = options.workload_source
    if workload is None:
        roles = set(manifest["roles"])
        flows = {flow["name"] for flow in manifest["flows"]}
        if (roles == {"controller", "console"} and
                flows == {"local_speed", "display_speed", "set_limit", "set_limit_reply"} and
                {board["architecture"] for board in manifest["boards"].values()} == {"x86_64"}):
            workload = REFERENCE_WORKLOAD
        else:
            return {}
    programs = {}
    for scenario, spec in sorted(manifest["scenarios"].items()):
        assembly = payload / "deployment" / spec["role_directory"]
        worker = root / "deployed" / scenario
        flags = shlex.quote(f"-ffile-prefix-map={root}=/usr/src/xlink")
        run([paths["cmake"], "-S", source / relative_path(workload), "-B", worker, "-G", "Ninja",
             f"-DCMAKE_MAKE_PROGRAM={paths['ninja']}", "-DCMAKE_BUILD_TYPE=MinSizeRel",
             f"-DCMAKE_PREFIX_PATH={payload / 'sdk'}", f"-DXLINK_GENERATED_DIR={assembly}",
             f"-DCMAKE_C_FLAGS={flags}"], source, env, log)
        run([paths["cmake"], "--build", worker, "--target", "xlink_deployed_worker",
             "--parallel", str(options.jobs)], source, env, log)
        output = payload / DEPLOYED / scenario
        output.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(worker / "xlink_deployed_worker", output)
        programs[scenario] = {"path": f"{DEPLOYED}/{scenario}", "sha256": digest(output)}
    return programs


def build_once(source_tar, root, metadata, options, paths, environment, log):
    root.mkdir()
    source = root / "source"
    build = root / "build"
    payload = root / "payload"
    extract(source_tar, source)
    prefix = shlex.quote(f"-ffile-prefix-map={root}=/usr/src/xlink")
    run([paths["cmake"], "-S", source, "-B", build, "-G", "Ninja",
         f"-DCMAKE_MAKE_PROGRAM={paths['ninja']}", "-DCMAKE_BUILD_TYPE=MinSizeRel",
         "-DXLINK_PROFILE=full", "-DXLINK_BUILD_TESTS=ON", "-DCMAKE_INSTALL_LIBDIR=lib",
         f"-DPython3_EXECUTABLE={sys.executable}", f"-DCMAKE_C_FLAGS={prefix}",
         f"-DCMAKE_CXX_FLAGS={prefix}"], source, environment, log)
    run([paths["cmake"], "--build", build, "--parallel", str(options.jobs)], source, environment, log)
    run([paths["cmake"], "--install", build, "--prefix", payload / "sdk"], source, environment, log)
    deployment = payload / "deployment"
    run([sys.executable, source / "tools/config/xlink_config.py",
         source / relative_path(options.deployment_source), "--output", deployment],
        source, environment, log)
    manifest, _ = verify_deployment(source, deployment, environment, log)
    campaign = build / BUILT_CAMPAIGN
    require(campaign.is_file() and os.access(campaign, os.X_OK), "candidate Fabric soak campaign was not built")
    (payload / CAMPAIGN).parent.mkdir()
    shutil.copy2(campaign, payload / CAMPAIGN)
    workloads = build_workers(source, root, payload, manifest, options, paths, environment, log)
    files = inventory(payload)
    require("sdk/lib/cmake/XLink/XLinkConfig.cmake" in files, "installed SDK CMake metadata is missing")
    configuration = {**metadata, "sdk_version": sdk_version(payload), "deployment": manifest["name"], "files": files,
                     "system_ir_sha256": manifest["system_ir_sha256"],
                     "deployment_manifest_sha256": files[MANIFEST], "deployment_lock_sha256": files[LOCK],
                     "fault_campaign_sha256": files[CAMPAIGN], "deployed_workloads": workloads}
    write_report(payload / PACKAGE, configuration, replace=False)
    return source, build, payload, {**files, PACKAGE: digest(payload / PACKAGE)}


def parse_ctest(path):
    root = ET.parse(path).getroot()
    require(root.tag in ("testsuite", "testsuites"), "expected CTest JUnit output")
    names = []
    counts = dict(passed=0, failed=0, skipped=0)
    for case in root.iter("testcase"):
        if case.find("skipped") is not None:
            counts["skipped"] += 1
        elif (case.find("failure") is not None or case.find("error") is not None or
              case.get("status", "run") != "run"):
            counts["failed"] += 1
        else:
            names.append(case.attrib["name"])
            counts["passed"] += 1
    require(names and counts["failed"] == counts["skipped"] == 0,
            f"native CTest failed or skipped checks: {counts}")
    missing = NATIVE_REQUIRED - set(names)
    require(not missing, f"native CTest lacks required checks: {sorted(missing)}")
    return {**counts, "sha256": digest(path)}


def build_package(args):
    require(sys.platform == "linux" and args.jobs > 0, "expected Linux and a positive build job limit")
    tree, epoch = exact_commit(args.revision)
    names = {"compiler": args.cc, "cxx": args.cxx, "cmake": "cmake", "ctest": "ctest",
             "ninja": "ninja", "git": "git", "python": sys.executable}
    tools = {key: tool(name) for key, name in names.items()}
    paths = {key: value[0] for key, value in tools.items()}
    environment = build_env(epoch, paths["compiler"], paths["cxx"])
    destination = args.output.resolve()
    destination.mkdir(parents=True, exist_ok=False)
    archive = destination / SOURCE_ARCHIVE
    source_archive(args.revision, archive)
    metadata = {"format": 2, "revision": args.revision, "git_tree": tree, "source_date_epoch": epoch,
                "source_sha256": digest(archive), "deployment_source": args.deployment_source,
                "workload_source": args.workload_source,
                "compiler_target": subprocess.check_output([paths["compiler"], "-dumpmachine"], text=True).strip(),
                "tools": {key: value[1] for key, value in tools.items()}}
    with tempfile.TemporaryDirectory(prefix=".rebuild-", dir=destination) as scratch:
        stage = Path(scratch)
        builds = []
        for name in ("first", "independent"):
            with (destination / f"{name}.log").open("wb") as log:
                builds.append(build_once(archive, stage / name, metadata, args, paths, environment, log))
        source, build, payload, files = builds[0]
        _, _, independent, independent_files = builds[1]
        differences = sorted(name for name in files.keys() | independent_files.keys()
                             if files.get(name) != independent_files.get(name))
        require(not differences, f"isolated rebuild differs in {differences}")
        package_tar(payload, files, destination / SDK_ARCHIVE, epoch)
        package_tar(independent, independent_files, stage / SDK_ARCHIVE, epoch)
        hashes = [digest(destination / SDK_ARCHIVE), digest(stage / SDK_ARCHIVE)]
        require(hashes[0] == hashes[1], "separate package archives are not byte identical")
        ctest = destination / NATIVE_REPORT
        with (destination / "ctest.log").open("wb") as log:
            run([paths["ctest"], "--test-dir", build, "--no-tests=error", "--output-on-failure",
                 "--parallel", str(args.jobs), "--output-junit", ctest], source, environment, log)
        native = parse_ctest(ctest)
        report = {"format": 1, "revision": args.revision, "git_tree": tree,
                  "sdk_version": sdk_version(payload),
                  "source_sha256": metadata["source_sha256"], "sdk_sha256": hashes[0],
                  "package_sha256": files[PACKAGE], "native": native,
                  "rebuild": {"scope": "two clean source, build and install roots on one host",
                              "archives_sha256": hashes, "architecture": platform.machine(),
                              "kernel": platform.release()}}
        write_report(destination / REPORT, report, replace=False)
    return report


def candidate_command(source, script, *arguments):
    completed = subprocess.run([sys.executable, source / script, *arguments], cwd=source,
                               capture_output=True, text=True, timeout=900)
    require(completed.returncode == 0, f"{script}: {completed.stderr.strip()}")
    return completed.stdout


def campaign_gate(directories, package, seconds, source, deployment, scenarios):
    workloads = package["deployed_workloads"]
    status = {"result": "pending", "required_seconds": seconds, "scenarios": {
        key: {"result": "pending" if key in workloads else "blocked", **workloads.get(key, {})}
        for key in sorted(scenarios)}}
    observed_scenarios = set()
    for directory in directories or ():
        observed = read_json(directory / "run.json")
        require(observed.get("workload") == "deployed", "release soak requires a deployed workload")
        scenario = observed["startup"]["scenario"]
        require(scenario in workloads and scenario not in observed_scenarios,
                "unexpected or duplicate deployed workload scenario")
        observed_scenarios.add(scenario)
        expected = {**deployment_contract(deployment / "manifest.json", scenario),
                    "revision": package["revision"], "binary_sha256": workloads[scenario]["sha256"]}
        require(all(observed.get(k) == v for k, v in expected.items()),
                "soak run belongs to a different worker or compiled deployment")
        item = status["scenarios"][scenario]
        if (directory / "seal.json").is_file():
            result = json.loads(candidate_command(source, "tests/qualification/soak.py", "verify", directory.resolve()))
            require(result.get("workload") == "deployed" and all(result.get(k) == v for k, v in expected.items()),
                    "sealed soak does not match the deployed candidate")
            if result["result"] == "duration-complete" and result["observed_elapsed_ns"] >= seconds * 10**9:
                item["result"] = "passed"
            item["observed"] = result
        else:
            item["observed"] = "unsealed"
    states = {row["result"] for row in status["scenarios"].values()}
    if states == {"passed"}:
        status["result"] = "passed"
    elif "blocked" in states:
        status["result"] = "blocked"
    return status


def hil_gate(manifest, evidence, review, package, source, scratch):
    require(bool(manifest) == bool(evidence), "physical HIL needs a manifest and its evidence directory")
    require(not any(review) or (manifest and all(review)), "physical review needs a complete evidence and trust set")
    if manifest is None:
        return {"result": "pending"}
    output = scratch / "physical-report.json"
    options = []
    if all(review):
        options = [item for flag, path in zip(("--independent-review", "--review-signature", "--review-public-key"),
                                             review) for item in (flag, path.resolve())]
    candidate_command(source, "tests/hil/qualify.py", manifest.resolve(), "--evidence", evidence.resolve(),
                      "--output", output, *options)
    report = read_json(output)
    identity = ("revision", "deployment", "deployment_manifest_sha256", "system_ir_sha256",
                "deployment_lock_sha256")
    require(all(report.get(key) == package[key] for key in identity),
            "physical HIL evidence belongs to a different candidate or deployment")
    if report["result"] == "physical-independent-review-required":
        return {"result": "pending", "observed": report["result"], "manifest_sha256": digest(manifest)}
    require(report["result"] == "physical-evidence-accepted" and report.get("independent_review"),
            "physical HIL requires independent review")
    return {"result": "passed", "manifest_sha256": digest(manifest),
            "qualification_plan_sha256": report["qualification_plan_sha256"],
            "mcu_families": report["mcu_families"], "scenarios": sorted(report["scenarios"]),
            "independent_review": report["independent_review"]}


def verify_package(args):
    directory = args.directory.resolve(strict=True)
    report = read_json(directory / REPORT)
    require(type(report["format"]) is int and report["format"] == 1 and revision(report["revision"]),
            "invalid rebuild report")
    if args.revision:
        require(report["revision"] == args.revision, "package was built from a different revision")
    require(digest(directory / SOURCE_ARCHIVE) == report["source_sha256"], "source archive digest mismatch")
    tree, epoch = exact_commit(report["revision"])
    require(tree == report["git_tree"], "package tree differs from the selected Git revision")
    archive = directory / SDK_ARCHIVE
    require(digest(archive) == report["sdk_sha256"] and
            report["rebuild"]["archives_sha256"] == [report["sdk_sha256"]] * 2,
            "SDK archive or second rebuild digest mismatch")
    require(parse_ctest(directory / NATIVE_REPORT) == report["native"], "native CTest report digest mismatch")
    with tempfile.TemporaryDirectory(prefix="xlink-verify-") as scratch:
        scratch = Path(scratch)
        regenerated = scratch / SOURCE_ARCHIVE
        source_archive(report["revision"], regenerated)
        require(digest(regenerated) == report["source_sha256"], "source archive differs from the selected Git revision")
        candidate = scratch / "candidate"
        extract(regenerated, candidate)
        payload = scratch / "bundle"
        extract(archive, payload)
        files = inventory(payload)
        require(files.pop(PACKAGE) == report["package_sha256"], "SDK package metadata digest mismatch")
        package = read_json(payload / PACKAGE)
        require(type(package["format"]) is int and package["format"] == 2 and
                package["files"] == files and all(sha(v) for v in files.values()) and
                files[CAMPAIGN] == package["fault_campaign_sha256"] and
                files[MANIFEST] == package["deployment_manifest_sha256"] and
                files[LOCK] == package["deployment_lock_sha256"] and
                package["source_date_epoch"] == epoch and package["sdk_version"] == sdk_version(payload) and
                all(package[key] == report[key] for key in ("revision", "git_tree", "source_sha256", "sdk_version")),
                "SDK archive files or candidate provenance differ")
        manifest, seconds = verify_deployment(candidate, payload / "deployment")
        require(manifest["name"] == package["deployment"] and
                manifest["system_ir_sha256"] == package["system_ir_sha256"], "deployment identity differs")
        workers = package["deployed_workloads"]
        require(workers.keys() <= manifest["scenarios"].keys() and
                all(row["path"] == f"{DEPLOYED}/{key}" and files[row["path"]] == row["sha256"]
                    for key, row in workers.items()),
                "deployed workload inventory differs from the compiled deployment")
        continuous = campaign_gate(args.soak, package, seconds, candidate, payload / "deployment",
                                   manifest["scenarios"])
        review = (args.hil_review, args.hil_review_signature, args.hil_review_public_key)
        physical = hil_gate(args.hil_manifest, args.hil_evidence, review, package, candidate, scratch)
    gates = {"package": {"result": "passed", "sdk_sha256": report["sdk_sha256"]},
             "clean_root_rebuild": {"result": "passed", **report["rebuild"]},
             "native_ctest": {"result": "passed", **report["native"]},
             "continuous_soak": continuous, "physical_hil": physical}
    return {"format": 1, "result": "package-verified", "revision": package["revision"],
            "sdk_version": package["sdk_version"],
            "deployment_manifest_sha256": package["deployment_manifest_sha256"],
            "fault_campaign_sha256": package["fault_campaign_sha256"],
            "deployed_workloads": package["deployed_workloads"], "gates": gates}


def required_gates(args, result):
    selected = {"continuous_soak": args.require_soak, "physical_hil": args.require_hil}
    if args.require_product:
        selected.update(dict.fromkeys(result["gates"], True))
    return sorted(key for key, required in selected.items()
                  if required and result["gates"][key]["result"] != "passed")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    build = commands.add_parser("build", help="rebuild and compare two clean roots, then test the candidate")
    build.add_argument("--revision", required=True)
    build.add_argument("--deployment-source", default="examples/generated/deployment_fabric.yaml")
    build.add_argument("--workload-source", help="candidate source directory for a product's deployed worker target")
    build.add_argument("--cc", default="cc")
    build.add_argument("--cxx", default="c++")
    build.add_argument("--jobs", type=int, default=4)
    build.add_argument("--output", required=True, type=Path, help="new package and build evidence directory")
    verify = commands.add_parser("verify", help="verify packaged files and optional continuous evidence")
    verify.add_argument("directory", type=Path)
    verify.add_argument("--revision")
    verify.add_argument("--soak", type=Path, action="append", help="one deployed evidence directory per scenario")
    verify.add_argument("--hil-manifest", type=Path)
    verify.add_argument("--hil-evidence", type=Path)
    verify.add_argument("--hil-review", type=Path)
    verify.add_argument("--hil-review-signature", type=Path)
    verify.add_argument("--hil-review-public-key", type=Path)
    verify.add_argument("--output", type=Path)
    verify.add_argument("--require-soak", action="store_true")
    verify.add_argument("--require-hil", action="store_true")
    verify.add_argument("--require-product", action="store_true",
                        help="require every SDK 5 software, continuous and physical product gate")
    args = parser.parse_args()
    try:
        if args.command == "build":
            result = build_package(args)
        else:
            require(not args.require_product or args.revision, "product qualification requires --revision")
            result = verify_package(args)
            missing = required_gates(args, result)
            if args.require_product:
                result["result"] = "product-pending" if missing else "product-qualified"
            if missing:
                result["unsatisfied_gates"] = missing
            if args.output:
                write_report(args.output, result, replace=False)
            if missing:
                print(json.dumps(result, indent=2))
                sys.exit(2)
        print(json.dumps(result, indent=2))
    except (ValueError, OSError, KeyError, TypeError, csv.Error, ET.ParseError, tarfile.TarError,
            subprocess.SubprocessError) as error:
        sys.exit(f"fabric release: {error}")


if __name__ == "__main__":
    main()
