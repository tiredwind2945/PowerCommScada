"""Prevent Python suites from silently disappearing from the CTest entry point."""
import ast
import json
from pathlib import Path
import subprocess
import sys
import unittest

ROOT = Path(__file__).resolve().parents[2]
BUILD = Path(sys.argv.pop(1)) if len(sys.argv) > 1 else ROOT / ".build/linux"


class RegistrationTests(unittest.TestCase):
    def test_retired_directories_cannot_gain_source_files(self):
        for directory in ("tests/tools", "web/src", "web/prototypes", "web/dev-preview"):
            sources = [str(path.relative_to(ROOT)) for path in (ROOT / directory).rglob("*")
                       if path.is_file() and path.suffix in {".py", ".cpp", ".h", ".mjs", ".cjs", ".js", ".jsx"}
                       and not any(part in {"dist", "node_modules", "__pycache__"} for part in path.parts)]
            self.assertEqual(sources, [], f"Use the documented replacement for {directory}")

    def test_python_suites_are_registered_and_executable(self):
        result = subprocess.run(["ctest", "--test-dir", str(BUILD), "--show-only=json-v1"],
                                capture_output=True, text=True, check=True)
        commands = [test.get("command", []) for test in json.loads(result.stdout)["tests"]]
        registered = {Path(arg).resolve() for command in commands for arg in command
                      if arg.endswith(".py")}
        for directory in ("tests/contracts", "tests/acceptance", "tests/support",
                          "tests/e2e", "tools/ops"):
            for source in (ROOT / directory).rglob("test_*.py"):
                tree = ast.parse(source.read_text(encoding="utf-8"))
                suites = [node for node in ast.walk(tree) if isinstance(node, ast.ClassDef)
                          and any(isinstance(base, ast.Attribute) and base.attr == "TestCase"
                                  for base in node.bases)]
                if not suites:
                    continue
                with self.subTest(source=str(source.relative_to(ROOT))):
                    self.assertIn(source.resolve(), registered, "Missing CTest registration")
                    guards = [node for node in tree.body if isinstance(node, ast.If)
                              and isinstance(node.test, ast.Compare)
                              and isinstance(node.test.left, ast.Name)
                              and node.test.left.id == "__name__"
                              and any(isinstance(value, ast.Constant) and value.value == "__main__"
                                      for value in node.test.comparators)]
                    # Some dual-purpose validators delegate from the guard to main().
                    reachable = list(guards)
                    functions = {node.name: node for node in tree.body
                                 if isinstance(node, ast.FunctionDef)}
                    visited = set()
                    for entry in reachable:
                        for node in ast.walk(entry):
                            if (isinstance(node, ast.Call) and isinstance(node.func, ast.Name)
                                    and node.func.id in functions and node.func.id not in visited):
                                visited.add(node.func.id)
                                reachable.append(functions[node.func.id])
                    self.assertTrue(any(isinstance(node, ast.Call)
                                        and isinstance(node.func, ast.Attribute)
                                        and isinstance(node.func.value, ast.Name)
                                        and node.func.value.id == "unittest"
                                        and node.func.attr == "main"
                                        for entry in reachable for node in ast.walk(entry)),
                                    "Direct execution must call unittest.main()")


if __name__ == "__main__":
    unittest.main()
