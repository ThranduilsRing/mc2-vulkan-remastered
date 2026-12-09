"""Where the generator writes its outputs. Set MC2_SCIFI_OUTPUT_ROOT to choose a folder."""
import os

SCIFI_OUTPUT_ROOT = os.environ.get("MC2_SCIFI_OUTPUT_ROOT", os.path.join(os.path.expanduser("~"), "mc2-scifi-kit-out")).replace("\\", "/")
