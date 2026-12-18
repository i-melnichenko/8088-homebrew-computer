"""PlatformIO extra script. USB Upload remains the default."""
import subprocess

Import("env")
subprocess.run([env.subst("$PYTHONEXE"), "ota.py", "prepare"], check=True)
env.AddCustomTarget(
    "ota", "$BUILD_DIR/${PROGNAME}.bin",
    env.VerboseAction('"$PYTHONEXE" ota.py upload "$SOURCE"', "Uploading Smart IO over HTTPS"),
    title="OTA Upload", description="Upload the current application to Smart IO in update mode")
