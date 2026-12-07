import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "integration"))
from simfixtures import build_sim, sim, pytest_configure  # noqa: E402,F401  (reuse simulator fixtures)
