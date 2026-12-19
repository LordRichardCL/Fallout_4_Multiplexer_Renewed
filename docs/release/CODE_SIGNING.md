# Signing the Windows package

Unsigned programs get Windows SmartScreen's "Windows protected your PC" screen and more antivirus warnings, and the F4SE plug-ins (DLLs) are flagged more often. CI signs every `.exe` and `.dll` in the package when a certificate is set up, and does nothing otherwise.

## Getting a certificate

Any of these gives a code signing certificate signtool can use:

- **A free certificate for open source projects**, such as [SignPath Foundation](https://signpath.org) (they sign on their own service, so the step here would be replaced by their GitHub action; their documentation has it), or the [Certum open source certificate](https://www.certum.eu) (low cost, kept on a smart card or in their cloud).
- **A commercial OV or EV certificate** (DigiCert, Sectigo, SSL.com, ...). Since 2023 these come on a hardware token or in the issuer's cloud signing service, not as a file, so CI then uses the issuer's signing tool or action instead of a .pfx file.
- **Azure Trusted Signing** (Microsoft's service, monthly fee), with its GitHub action.

A certificate that is a plain `.pfx` file works with the step as it is.

## Setting it up for the step in `.github/workflows/build.yml`

1. In PowerShell: `[Convert]::ToBase64String([IO.File]::ReadAllBytes("cert.pfx")) | Set-Clipboard`
2. On GitHub: **Settings → Secrets and variables → Actions → New repository secret**:
   - `WINDOWS_SIGNING_PFX`: the text from step 1;
   - `WINDOWS_SIGNING_PASSWORD`: the .pfx password.
3. Push. The step *Sign the programs and plug-ins* says how many files it signed, and verifies each signature. The smoke test then runs on the signed package.

Signatures are timestamped (DigiCert's timestamp server), so they stay valid after the certificate expires.

## Until then

Release zips carry GitHub's signed build provenance (`gh attestation verify <zip> --repo LordRichardCL/Fallout_4_Multiplexer_Renewed`) and a SHA-256 in the release text, so a download can be checked without a signature. SmartScreen's screen can be passed with **More info → Run anyway**; the README and the mod page say so.
