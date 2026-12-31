"""docs-deploy.yml pushes to gh-pages, which also holds the firmware the web flasher installs.

These checks keep the parts that run a branch's own code away from the token that can write
there. They read the workflow as text, so they need no YAML library.
"""

import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
import unittest

WORKFLOW = Path(__file__).resolve().parents[2] / ".github" / "workflows" / "docs-deploy.yml"


def indent_of(line):
    return len(line) - len(line.lstrip())


def block(lines, start):
    """The lines nested under lines[start]."""
    body = []
    for line in lines[start + 1 :]:
        if line.strip() and indent_of(line) <= indent_of(lines[start]):
            break
        body.append(line)
    return body


def jobs():
    lines = WORKFLOW.read_text(encoding="utf-8").splitlines()
    under_jobs = block(lines, lines.index("jobs:"))
    return {
        line.strip().rstrip(":"): block(under_jobs, i)
        for i, line in enumerate(under_jobs)
        if re.fullmatch(r"  [\w-]+:", line)
    }


def run_script(job, step_name):
    """The script of the named step: a `run: |` block or a one-line `run:`."""
    start = next(i for i, line in enumerate(job) if line.strip() == "- name: " + step_name)
    step = block(job, start)
    at = next(i for i, line in enumerate(step) if line.strip().startswith("run:"))
    inline = step[at].strip()[len("run:") :].strip()
    return inline if inline != "|" else "\n".join(block(step, at))


class DocsDeployWorkflowTest(unittest.TestCase):
    def setUp(self):
        self.text = WORKFLOW.read_text(encoding="utf-8")
        self.jobs = jobs()

    def test_only_the_deploy_job_can_write(self):
        top_level = self.text.split("\njobs:")[0]
        self.assertIn("permissions:\n  contents: read\n", top_level)
        self.assertEqual(set(self.jobs), {"build", "deploy"})
        self.assertNotIn("permissions:", "\n".join(self.jobs["build"]))
        self.assertIn("    permissions:\n      contents: write\n", "\n".join(self.jobs["deploy"]) + "\n")
        for unused in ("pages: write", "id-token: write"):
            self.assertNotIn(unused, self.text)

    def test_the_job_that_runs_branch_code_keeps_no_token(self):
        build = "\n".join(self.jobs["build"])
        for branch_code in ("run: pip install -r docs/requirements.txt", "run: mkdocs build --strict"):
            self.assertIn(branch_code, build)
            self.assertNotIn(branch_code, "\n".join(self.jobs["deploy"]))
        self.assertIn("persist-credentials: false", build)
        self.assertNotIn("secrets.", build)

    def test_no_script_contains_a_value_from_the_event(self):
        for name, job in self.jobs.items():
            for i, line in enumerate(job):
                if not line.strip().startswith(("run:", "- run:")):
                    continue
                script = line + "\n".join(block(job, i))
                self.assertNotIn("${{", script, name)

    @unittest.skipUnless(shutil.which("bash"), "needs bash")
    def test_a_branch_name_is_never_run_and_stays_under_preview(self):
        script = run_script(self.jobs["deploy"], "Set deploy path")
        for ref, folder in [
            ("main", "."),
            ("docs/new-page", "preview/docs-new-page"),
            ("123/merge", "preview/123-merge"),
            ("feature/$(touch subshell)`touch backtick`\";touch quoted;\"", None),
            ("feature/../../releases", "preview/feature-..-..-releases"),
        ]:
            with tempfile.TemporaryDirectory() as directory:
                output = Path(directory) / "output"
                output.touch()
                subprocess.run(
                    ["bash", "-e", "-c", script],
                    cwd=directory,
                    env={**os.environ, "REF_NAME": ref, "GITHUB_OUTPUT": str(output)},
                    check=True,
                )
                self.assertEqual(os.listdir(directory), ["output"], ref)
                deploy_dir = re.search(r"^deploy_dir=(.*)$", output.read_text(), re.M).group(1)
            if folder:
                self.assertEqual(deploy_dir, folder)
            self.assertRegex(deploy_dir, r"^(\.|preview/[A-Za-z0-9._-]+)$")
            self.assertNotIn("/", deploy_dir[len("preview/") :])

    def test_the_site_cannot_bring_its_own_firmware_folder(self):
        script = run_script(self.jobs["deploy"], "Deploy to gh-pages")
        self.assertIn("rm -rf ../site/preview ../site/releases ../site/badges\n", script)
        self.assertLess(script.index("rm -rf ../site/preview"), script.index("cp -r ../site/. ."))


if __name__ == "__main__":
    unittest.main()
