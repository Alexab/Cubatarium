"""Restore empty Git options dropped by MSBuild for the version command only."""
import os
import subprocess
import sys


def version_environment(source, indices):
    env = source.copy()
    for index in indices.split(","):
        if index.isdecimal() and f"GIT_CONFIG_KEY_{index}" in env:
            env.setdefault(f"GIT_CONFIG_VALUE_{index}", "")
    return env


if __name__ == "__main__":
    # Passing an explicit environment block preserves empty values on Windows.
    # Assigning os.environ directly would remove those entries in the CRT.
    sys.exit(subprocess.call(sys.argv[2:], env=version_environment(os.environ, sys.argv[1])))
