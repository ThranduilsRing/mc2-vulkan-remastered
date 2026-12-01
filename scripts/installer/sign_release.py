"""Sign and verify release binaries using Windows Azure Artifact Signing."""
import argparse
import glob
import os
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import proc


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("files", nargs="+")
    parser.add_argument("--metadata", type=Path, default=Path(__file__).with_name("signing-metadata.json"))
    args = parser.parse_args()
    if sys.platform != "win32":
        parser.error("Authenticode signing requires the Windows SDK and Azure signing client")
    if not args.metadata.is_file():
        parser.error(f"Missing Artifact Signing metadata: {args.metadata}")
    sdk = Path(os.environ["ProgramFiles(x86)"]) / "Windows Kits/10/bin"
    signtools = sorted(sdk.glob("*/x64/signtool.exe"), reverse=True)
    patterns = [
        str(Path(os.environ["ProgramFiles"]) / "Microsoft Visual Studio/*/*/MSBuild/Microsoft/VisualStudio/v*/TrustedSigning/*/Azure.CodeSigning.Dlib.dll"),
        str(Path(os.environ["ProgramFiles(x86)"]) / "Microsoft SDKs/TrustedSigning/*/Azure.CodeSigning.Dlib.dll"),
        str(Path(os.environ["LOCALAPPDATA"]) / "Microsoft/MicrosoftTrustedSigningClientTools/Azure.CodeSigning.Dlib.dll"),
    ]
    dlibs = [path for pattern in patterns for path in glob.glob(pattern)]
    if not signtools or not dlibs:
        parser.error("Install the Windows SDK and Microsoft.Azure.TrustedSigningClientTools")
    for file in args.files:
        if not Path(file).is_file():
            parser.error(f"not found: {file}")
        proc.run([str(signtools[0]), "sign", "/v", "/fd", "SHA256", "/tr",
                  "http://timestamp.acs.microsoft.com", "/td", "SHA256", "/dlib", dlibs[0],
                  "/dmdf", str(args.metadata), file], check=True)
        proc.run([str(signtools[0]), "verify", "/pa", "/v", file], check=True)
        print(f"SIGNED OK: {file}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
