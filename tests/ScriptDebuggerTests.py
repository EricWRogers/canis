"""Build a tiny symbol-bearing target and drive it through Canis's real DAP client."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile

client, language, compiler, adapter = sys.argv[1:]
with tempfile.TemporaryDirectory(prefix="canis debug ") as directory:
    root = Path(directory).resolve()
    body = """    int speed = 41;
    speed++;
    speed++;
    return speed-43;
"""
    if language == "native":
        source = root / "Probe.cpp"
        source.write_text("int globalCounter; int main()\n{\n" + body + "}\n")
        target = root / "probe"
        subprocess.run([compiler, "-g", "-O0", str(source), "-o", str(target)], check=True)
    else:
        source = root / "Probe.cs"
        source.write_text("class Probe {\nstatic int Main() {\n" + body + "}}\n")
        project = root / "Probe.csproj"
        project.write_text('<Project Sdk="Microsoft.NET.Sdk"><PropertyGroup><OutputType>Exe</OutputType>'
                           '<TargetFramework>net10.0</TargetFramework></PropertyGroup></Project>')
        target = root / "bin/Debug/net10.0/Probe.dll"
        subprocess.run([compiler, "build", str(project)], check=True)
    env = os.environ.copy()
    env["PATH"] = str(Path(adapter).parent) + os.pathsep + env["PATH"]
    subprocess.run([client, language, str(target), str(source)], check=True, env=env, timeout=45)
