DUCO BLE Miner portable executable volume package

Upload/download every miner.exe.partNNN.zip file together with manifest.json,
ASSEMBLE_PORTABLE_EXE.bat, and ASSEMBLE_PORTABLE_EXE.ps1. Keep all files in
one folder. Each ZIP contains one compressed piece of the original portable
EXE; they are not independently runnable.

On Windows, run ASSEMBLE_PORTABLE_EXE.bat. PowerShell is built into Windows;
no administrator access, 7-Zip, Python, or other installer is needed. The
assembler checks each ZIP and chunk SHA-256, reconstructs the exact EXE into
miner.exe, verifies its size and final SHA-256, and writes miner.exe.sha256.
It refuses to overwrite a different existing miner.exe unless run with
ASSEMBLE_PORTABLE_EXE.bat -Force; in that case it makes a timestamped backup.

The assembler writes a timestamped log under logs and prints its exact path.
If a part is missing or damaged, download that part again and rerun the
assembler. Do not rename the volume files.
