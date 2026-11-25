#!/usr/bin/python3
import os,sys
from pathlib import Path
sys.dont_write_bytecode=True
root=Path(__file__).resolve().parents[1]
sys.path.insert(0,str(root/'install/current/share/powercomm/product'))
import runtime
record,release,_=runtime.load_deployment(root/'install/deployment.json')
command,environment=runtime.command_environment(record,release,'Scada')
os.execve(command[0],command,environment)
