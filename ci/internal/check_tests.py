import os
import sys
import xml.etree.ElementTree as ET


def check(root: ET.Element, pinned: bool) -> None:
    if root.tag != "testsuite" or int(root.attrib["tests"]) < 1:
        raise ValueError("Expected a nonempty CTest suite")
    if any(int(root.get(key, "0")) for key in ("disabled", "errors")) or any(
        int(root.attrib[key]) for key in ("skipped", "failures")
    ):
        raise ValueError(f"Invalid CTest JUnit summary: {root.attrib}")
    if pinned:
        output = root.findtext("testcase[@name='native-face-model']/system-out", "")
        if "Pinned ONNX inference passed" not in output.splitlines():
            raise ValueError("native-face-model did not run pinned ONNX inference")


if __name__ == "__main__":
    check(ET.parse(sys.argv[1]).getroot(), "HOWDY_FACE_MODEL_FIXTURE_DIR" in os.environ)
