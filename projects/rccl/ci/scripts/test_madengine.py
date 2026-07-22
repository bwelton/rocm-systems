#!/usr/bin/env python3
"""Run MADEngine AI workloads against CI-built RCCL and track performance.

This script handles:
  1. Installing madengine from source into the CI venv
  2. Building a Docker overlay image with the CI-built RCCL
  3. Generating a manifest.json for the requested workload
  4. Running the workload via `madengine run`
  5. Parsing perf.csv results and checking for regressions
  6. Appending results to a JSONL datastore for trend analysis

Usage from GitHub Actions (on ruby-linux-slurm-scale-runner):
  python projects/rccl/ci/scripts/test_madengine.py \
      --artifact-dir /apps/cvs_tests/dist_new/dist/rocm \
      --workload llama-3.1-70b-training \
      --cluster ruby \
      --nodes 2 \
      --results-dir /apps/rccl-ci/perf
"""

import argparse
import csv
import json
import logging
import os
import subprocess
import sys
import tempfile
from datetime import datetime, timezone
from pathlib import Path

from rccl_ci_utils import (
    find_rccl_library,
    send_email_report,
    send_teams_webhook,
    set_github_output,
    write_github_summary,
)

logging.basicConfig(level=logging.INFO, format="%(levelname)s: %(message)s")
log = logging.getLogger(__name__)

PERF_DATASTORE = "madengine_results.jsonl"
REGRESSION_WINDOW = 5
REGRESSION_THRESHOLD_TRAINING = 0.02  # 2%
REGRESSION_THRESHOLD_INFERENCE = 0.05  # 5%

MADENGINE_REPO = "https://github.com/ROCm/madengine.git"
MAD_REPO = "https://github.com/ROCm/MAD.git"

WORKLOAD_CONFIGS = {
    "llama-3.1-70b-training": {
        "type": "training",
        "model_repo": "primus_pyt_megatron_lm_train_llama-3.1-70b_scaleout",
        "base_image": "rocm/primus:v26.3",
        "gpu_target": "gfx950",
        "precision": "bf16",
        "metric_key": "tokens_per_second_per_gpu",
        "reference_values": {
            "2N": 1685,
            "4N": 1600,
            "16N": 1685,
            "32N": 1485,
            "44N": 1432,
        },
        "slurm_partition": "meta64",
        "gpus_per_node": 8,
        "time_limit": "02:00:00",
        "container_mounts": ["/shared:/shared"],
    },
    "llama-4-scout-training": {
        "type": "training",
        "model_repo": "primus_pyt_megatron_lm_train_llama-4-scout-17b-16e_scaleout",
        "base_image": "rocm/primus:v26.3",
        "gpu_target": "gfx950",
        "precision": "bf16",
        "metric_key": "tokens_per_second_per_gpu",
        "reference_values": {
            "2N": 2734,
            "4N": 2337,
        },
        "slurm_partition": "meta64",
        "gpus_per_node": 8,
        "time_limit": "02:00:00",
        "container_mounts": ["/shared:/shared"],
    },
}

CLUSTER_CONFIGS = {
    "ruby": {
        "gpu_target": "gfx950",
        "slurm_partition": "meta64",
        "nccl_env": {
            "NCCL_NET": "IB",
            "NCCL_IB_HCA": "bnxt_re0,bnxt_re1,bnxt_re2,bnxt_re3,bnxt_re4,bnxt_re5,bnxt_re6,bnxt_re7",
            "NCCL_IB_GID_INDEX": "3",
            "NCCL_DEBUG": "WARN",
        },
        "results_base": "/apps/rccl-ci/perf",
    },
}


def install_madengine(work_dir: Path) -> Path:
    """Clone and install madengine into the current Python environment."""
    madengine_dir = work_dir / "madengine"
    mad_dir = work_dir / "MAD"

    if not madengine_dir.exists():
        log.info("Cloning madengine...")
        subprocess.run(
            ["git", "clone", "--depth=1", MADENGINE_REPO, str(madengine_dir)],
            check=True,
        )

    if not mad_dir.exists():
        log.info("Cloning MAD models...")
        subprocess.run(
            ["git", "clone", "--depth=1", MAD_REPO, str(mad_dir)],
            check=True,
        )

    log.info("Installing madengine...")
    subprocess.run(
        [sys.executable, "-m", "pip", "install", "-e", str(madengine_dir / "madengine")],
        check=True,
    )

    result = subprocess.run(
        ["madengine", "--version"],
        capture_output=True, text=True,
    )
    if result.returncode == 0:
        log.info("madengine version: %s", result.stdout.strip())
    else:
        log.warning("madengine --version failed, but install may still be usable")

    return madengine_dir


def get_rccl_commit() -> str:
    """Get the current RCCL commit hash from git or environment."""
    commit = os.environ.get("RCCL_COMMIT_HASH", "")
    if commit:
        return commit

    try:
        result = subprocess.run(
            ["git", "rev-parse", "HEAD"],
            capture_output=True, text=True, check=True,
        )
        return result.stdout.strip()[:12]
    except (subprocess.CalledProcessError, FileNotFoundError):
        return "unknown"


def build_rccl_overlay_image(
    rccl_lib: Path,
    base_image: str,
    gpu_target: str,
    work_dir: Path,
) -> str:
    """Build a Docker overlay image with the CI-built RCCL."""
    rccl_commit = get_rccl_commit()
    tag = f"{base_image}-rccl-{rccl_commit}"

    result = subprocess.run(
        ["docker", "image", "inspect", tag],
        capture_output=True,
    )
    if result.returncode == 0:
        log.info("Overlay image already exists: %s", tag)
        return tag

    dockerfile = work_dir / "Dockerfile.rccl-overlay"
    rccl_lib_dir = rccl_lib.parent

    dockerfile.write_text(f"""\
FROM {base_image}
COPY rccl_libs/ /opt/rccl/lib/
ENV LD_LIBRARY_PATH=/opt/rccl/lib:${{LD_LIBRARY_PATH}}
ENV RCCL_HOME=/opt/rccl
ENV NCCL_DEBUG=WARN
""")

    staging_dir = work_dir / "rccl_libs"
    staging_dir.mkdir(exist_ok=True)
    for so_file in rccl_lib_dir.glob("librccl*"):
        dest = staging_dir / so_file.name
        if not dest.exists():
            subprocess.run(["cp", "-L", str(so_file), str(dest)], check=True)

    log.info("Building overlay image: %s", tag)
    subprocess.run(
        ["docker", "build", "-t", tag, "-f", str(dockerfile), str(work_dir)],
        check=True,
    )
    log.info("Overlay image built: %s", tag)
    return tag


def generate_manifest(
    workload_name: str,
    workload_config: dict,
    cluster_config: dict,
    overlay_image: str,
    nodes: int,
    work_dir: Path,
) -> Path:
    """Generate a madengine manifest.json for the workload."""
    gpus_per_node = workload_config["gpus_per_node"]
    total_gpus = nodes * gpus_per_node

    nccl_env = cluster_config.get("nccl_env", {})
    env_vars = {
        **nccl_env,
        "NCCL_DEBUG": "WARN",
    }

    hf_token = os.environ.get("MAD_SECRETS_HFTOKEN", "")
    if hf_token:
        env_vars["HF_TOKEN"] = hf_token

    manifest = {
        "model_repo": workload_config["model_repo"],
        "built_images": {
            "overlay": {
                "docker_image": overlay_image,
                "local_image": True,
                "base_docker": overlay_image,
            },
        },
        "slurm": {
            "partition": cluster_config.get("slurm_partition", workload_config["slurm_partition"]),
            "nodes": nodes,
            "ntasks_per_node": gpus_per_node,
            "gpus_per_node": gpus_per_node,
            "time": workload_config["time_limit"],
            "exclusive": True,
        },
        "env": env_vars,
    }

    if workload_config.get("container_mounts"):
        manifest["container_mounts"] = workload_config["container_mounts"]

    manifest_path = work_dir / "manifest.json"
    manifest_path.write_text(json.dumps(manifest, indent=2))
    log.info("Manifest written to: %s", manifest_path)
    log.info("Manifest contents:\n%s", json.dumps(manifest, indent=2))
    return manifest_path


def run_madengine(
    manifest_path: Path,
    output_csv: Path,
    work_dir: Path,
    timeout_minutes: int = 120,
) -> int:
    """Run madengine with the given manifest and return the exit code."""
    cmd = [
        "madengine", "run",
        "-m", str(manifest_path),
        "-o", str(output_csv),
        "--live-output",
        "--verbose",
    ]

    log.info("Running: %s", " ".join(cmd))
    log.info("Timeout: %d minutes", timeout_minutes)

    try:
        proc = subprocess.run(
            cmd,
            cwd=work_dir,
            timeout=timeout_minutes * 60,
        )
        log.info("madengine exit code: %d", proc.returncode)
        return proc.returncode
    except subprocess.TimeoutExpired:
        log.error("madengine timed out after %d minutes", timeout_minutes)
        return 124


def parse_perf_csv(csv_path: Path, metric_key: str) -> dict:
    """Parse madengine perf.csv and extract the key metric."""
    if not csv_path.exists():
        log.error("perf.csv not found at %s", csv_path)
        return {}

    log.info("Parsing perf.csv: %s", csv_path)
    results = {}
    with open(csv_path) as f:
        reader = csv.DictReader(f)
        for row in reader:
            log.info("perf.csv row: %s", dict(row))
            for key, value in row.items():
                results[key] = value

    return results


def check_regression(
    results_dir: Path,
    workload_name: str,
    scale: str,
    current_value: float,
    workload_type: str,
) -> tuple[bool, str]:
    """Check if current metric is a regression vs rolling average.

    Returns (is_regression, message).
    """
    datastore = results_dir / PERF_DATASTORE
    if not datastore.exists():
        return False, "No historical data yet — skipping regression check"

    threshold = (
        REGRESSION_THRESHOLD_TRAINING
        if workload_type == "training"
        else REGRESSION_THRESHOLD_INFERENCE
    )

    historical = []
    with open(datastore) as f:
        for line in f:
            line = line.strip()
            if not line:
                continue
            try:
                entry = json.loads(line)
                if (
                    entry.get("workload") == workload_name
                    and entry.get("scale") == scale
                    and entry.get("status") == "pass"
                    and entry.get("metric_value") is not None
                ):
                    historical.append(entry["metric_value"])
            except json.JSONDecodeError:
                continue

    if len(historical) < 3:
        return False, f"Only {len(historical)} historical data points — need at least 3 for regression check"

    window = historical[-REGRESSION_WINDOW:]
    rolling_avg = sum(window) / len(window)
    pct_change = (current_value - rolling_avg) / rolling_avg

    msg = (
        f"Current: {current_value:.1f}, "
        f"Rolling avg ({len(window)} runs): {rolling_avg:.1f}, "
        f"Change: {pct_change:+.1%}, "
        f"Threshold: -{threshold:.0%}"
    )

    if pct_change < -threshold:
        return True, f"REGRESSION DETECTED — {msg}"

    return False, f"No regression — {msg}"


def append_result(
    results_dir: Path,
    workload_name: str,
    scale: str,
    metric_value: float | None,
    status: str,
    rccl_commit: str,
    extra: dict | None = None,
) -> None:
    """Append a result entry to the JSONL datastore."""
    results_dir.mkdir(parents=True, exist_ok=True)
    datastore = results_dir / PERF_DATASTORE

    entry = {
        "run_id": os.environ.get("GITHUB_RUN_ID", "local"),
        "timestamp": datetime.now(timezone.utc).isoformat(),
        "commit": rccl_commit,
        "workload": workload_name,
        "scale": scale,
        "metric_value": metric_value,
        "status": status,
    }
    if extra:
        entry.update(extra)

    with open(datastore, "a") as f:
        f.write(json.dumps(entry) + "\n")
    log.info("Result appended to %s", datastore)

    run_id = os.environ.get("GITHUB_RUN_ID", "local")
    run_dir = results_dir / "runs" / run_id
    run_dir.mkdir(parents=True, exist_ok=True)


def generate_summary_report(
    workload_name: str,
    scale: str,
    exit_code: int,
    metric_value: float | None,
    regression_msg: str,
    rccl_commit: str,
    cluster: str,
) -> str:
    """Generate a plain-text summary report."""
    status = "PASSED" if exit_code == 0 else "FAILED"
    lines = [
        "RCCL MADEngine Workload Test Report",
        "=" * 40,
        f"Status:     {status}",
        f"Date:       {datetime.now(timezone.utc).strftime('%Y-%m-%d %H:%M:%S UTC')}",
        "",
        f"Workload:   {workload_name}",
        f"Scale:      {scale}",
        f"Cluster:    {cluster}",
        f"RCCL:       {rccl_commit}",
        "",
    ]

    if metric_value is not None:
        lines.append(f"Throughput: {metric_value:.1f} tok/s/GPU")
    else:
        lines.append("Throughput: N/A (workload did not produce metrics)")

    lines.append("")
    lines.append(f"Regression: {regression_msg}")
    lines.append("")

    run_url = os.environ.get("GITHUB_SERVER_URL", "")
    repo = os.environ.get("GITHUB_REPOSITORY", "")
    run_id = os.environ.get("GITHUB_RUN_ID", "")
    if run_url and repo and run_id:
        lines.append(f"CI run: {run_url}/{repo}/actions/runs/{run_id}")

    return "\n".join(lines)


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument(
        "--artifact-dir",
        type=Path,
        required=True,
        help="Directory containing CI-built RCCL artifacts",
    )
    parser.add_argument(
        "--workload",
        type=str,
        required=True,
        choices=list(WORKLOAD_CONFIGS.keys()),
        help="Workload to run",
    )
    parser.add_argument(
        "--cluster",
        type=str,
        required=True,
        choices=list(CLUSTER_CONFIGS.keys()),
        help="Target cluster",
    )
    parser.add_argument(
        "--nodes",
        type=int,
        default=2,
        help="Number of nodes to allocate (default: 2)",
    )
    parser.add_argument(
        "--results-dir",
        type=Path,
        default=None,
        help="Directory for JSONL datastore and run artifacts (default: cluster-specific path)",
    )
    parser.add_argument(
        "--work-dir",
        type=Path,
        default=None,
        help="Working directory for madengine install, overlay build, etc.",
    )
    parser.add_argument(
        "--timeout-minutes",
        type=int,
        default=120,
        help="Timeout for madengine run in minutes (default: 120)",
    )
    parser.add_argument(
        "--notify-email",
        type=str,
        default="",
        help="Send summary report to this email address",
    )
    parser.add_argument(
        "--teams-webhook",
        type=str,
        default="",
        help="Send summary report to this Teams webhook URL",
    )
    parser.add_argument(
        "--skip-overlay-build",
        action="store_true",
        help="Skip Docker overlay build (use pre-built image specified via --overlay-image)",
    )
    parser.add_argument(
        "--overlay-image",
        type=str,
        default="",
        help="Pre-built overlay image to use (requires --skip-overlay-build)",
    )

    args = parser.parse_args()

    workload_config = WORKLOAD_CONFIGS[args.workload]
    cluster_config = CLUSTER_CONFIGS[args.cluster]
    rccl_commit = get_rccl_commit()
    scale = f"{args.nodes}N/{args.nodes * workload_config['gpus_per_node']}GPU"

    results_dir = args.results_dir or Path(cluster_config["results_base"])
    work_dir = args.work_dir or Path(tempfile.mkdtemp(prefix="madengine_ci_"))
    log.info("Work directory: %s", work_dir)
    log.info("Results directory: %s", results_dir)

    # Step 1: Find RCCL library
    rccl_lib = find_rccl_library(args.artifact_dir)
    log.info("RCCL library: %s", rccl_lib)

    # Step 2: Install madengine
    install_madengine(work_dir)

    # Step 3: Build overlay image (or use pre-built)
    if args.skip_overlay_build:
        if not args.overlay_image:
            log.error("--skip-overlay-build requires --overlay-image")
            sys.exit(1)
        overlay_image = args.overlay_image
    else:
        overlay_image = build_rccl_overlay_image(
            rccl_lib,
            workload_config["base_image"],
            cluster_config["gpu_target"],
            work_dir,
        )

    # Step 4: Generate manifest
    manifest_path = generate_manifest(
        args.workload,
        workload_config,
        cluster_config,
        overlay_image,
        args.nodes,
        work_dir,
    )

    # Step 5: Run the workload
    output_csv = work_dir / "perf.csv"
    exit_code = run_madengine(manifest_path, output_csv, work_dir, args.timeout_minutes)

    # Step 6: Parse results
    metric_value = None
    if output_csv.exists():
        perf_data = parse_perf_csv(output_csv, workload_config["metric_key"])
        metric_key = workload_config["metric_key"]
        if metric_key in perf_data:
            try:
                metric_value = float(perf_data[metric_key])
                log.info("Metric %s = %.1f", metric_key, metric_value)
            except (ValueError, TypeError):
                log.warning("Could not parse metric %s: %s", metric_key, perf_data.get(metric_key))

        run_id = os.environ.get("GITHUB_RUN_ID", "local")
        run_artifacts = results_dir / "runs" / run_id
        run_artifacts.mkdir(parents=True, exist_ok=True)
        subprocess.run(["cp", str(output_csv), str(run_artifacts / "perf.csv")], check=True)
    else:
        log.warning("No perf.csv produced — workload may have failed")

    # Step 7: Regression check
    regression_msg = "N/A"
    is_regression = False
    if metric_value is not None:
        is_regression, regression_msg = check_regression(
            results_dir,
            args.workload,
            scale,
            metric_value,
            workload_config["type"],
        )
        if is_regression:
            log.warning(regression_msg)
            exit_code = max(exit_code, 1)
        else:
            log.info(regression_msg)

    # Step 8: Append result to datastore
    status = "pass" if exit_code == 0 else "fail"
    append_result(
        results_dir,
        args.workload,
        scale,
        metric_value,
        status,
        rccl_commit,
        extra={"cluster": args.cluster, "overlay_image": overlay_image},
    )

    # Step 9: Generate and distribute report
    report = generate_summary_report(
        args.workload, scale, exit_code, metric_value,
        regression_msg, rccl_commit, args.cluster,
    )
    log.info("\n%s", report)
    write_github_summary(report)
    set_github_output("madengine_status", status)
    if metric_value is not None:
        set_github_output("madengine_metric", f"{metric_value:.1f}")

    summary_path = work_dir / "madengine_summary.txt"
    summary_path.write_text(report)

    report_status = "PASSED" if exit_code == 0 else "FAILED"
    if args.notify_email:
        send_email_report(report, args.notify_email, report_status,
                          subject_prefix=f"RCCL MADEngine {args.workload}")
    if args.teams_webhook:
        send_teams_webhook(report, args.teams_webhook, report_status,
                           subject_prefix=f"RCCL MADEngine {args.workload}")

    sys.exit(exit_code)


if __name__ == "__main__":
    main()
