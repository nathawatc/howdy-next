"""Require a nonempty, entirely executed CTest JUnit suite (INV-TEST-002)."""

import argparse
import xml.etree.ElementTree as ET

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("report")
parser.add_argument("--pinned", action="store_true", help="require real ONNX inference")
args = parser.parse_args()
root = ET.parse(args.report).getroot()
cases = root.findall("testcase")
if root.tag != "testsuite" or not cases or len(cases) != int(root.attrib["tests"]):
    raise SystemExit(f"Invalid or empty CTest suite: {root.tag} {root.attrib}")
for case in cases:
    if case.get("status") != "run" or any(
        case.find(tag) is not None for tag in ("skipped", "failure", "error")
    ):
        raise SystemExit(f"{case.attrib}: {case.findtext('system-out', '')}")
if any(int(root.attrib[key]) for key in ("skipped", "disabled", "failures")) or int(
    root.get("errors", "0")
):
    raise SystemExit(f"Invalid CTest summary: {root.attrib}")
if args.pinned:
    output = root.findtext("testcase[@name='native-face-model-pinned']/system-out", "")
    if "Pinned ONNX inference passed" not in output.splitlines():
        raise SystemExit("native-face-model-pinned did not run pinned ONNX inference")
