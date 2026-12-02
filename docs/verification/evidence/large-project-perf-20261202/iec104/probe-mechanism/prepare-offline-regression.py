"""Compile the exact observed-output/offline-source regression method against the experimental archive."""
import os, shlex, subprocess
from pathlib import Path
here=Path(__file__).resolve().parent
build=Path(os.environ.get("FORWARD_BUILD_DIR","/tmp/powercomm-perf-delivery-0kRV6T/build"))
cache=(build/"CMakeCache.txt").read_text().splitlines()
framework=Path(next(l.split("=",1)[1] for l in cache if l.startswith("POWERCOMMFRAMEWORK_SOURCE_DIR:PATH=")))
qtcmake=Path(next(l.split("=",1)[1] for l in cache if l.startswith("Qt6_DIR:PATH=")))
testroot=framework/"app/tests"
text=(testroot/"suites/runtime_tests.cpp").read_text()
name="observedOutputBarrierRejectsPartialAndAllowsOfflineSource"
start=text.index(f"void RuntimeTests::{name}()")
end=text.index("\nvoid RuntimeTests::",start+1)
cpp=here/"observed-offline.cpp"
cpp.write_text('#include "'+str(testroot/"support/test_support.h")+'"\n#include <QScopeGuard>\n'
               'class RuntimeTests : public QObject { Q_OBJECT\nprivate slots:\nvoid '+name+'();\n};\n'
               +text[start:end]+'\nQTEST_GUILESS_MAIN(RuntimeTests)\n#include "observed-offline.moc"\n')
subprocess.run([qtcmake.parents[2]/"libexec/moc",cpp,"-o",cpp.with_suffix(".moc")],check=True)
plans=subprocess.check_output(["ninja","-C",build,"-t","commands","powercommscada_integration_mysql_runtime_bundle"],text=True).splitlines()
cc=shlex.split(next(cmd for cmd in plans if " -c " in cmd and cmd.endswith("/test_mysql_runtime_bundle.cpp")))
obj=here/"observed-offline.o"
for flag,val in (("-MT",str(obj)),("-MF",str(obj)+".d"),("-o",str(obj)),("-c",str(cpp))):
    cc[cc.index(flag)+1]=val
subprocess.run(cc,cwd=build,check=True)
cmd=shlex.split(next(cmd for cmd in plans if " -o tests/integration/powercommscada_integration_mysql_runtime_bundle " in cmd))
link=cmd[cmd.index("&&")+1:cmd.index("&&",2)]
link=[arg for arg in link if not arg.endswith(".cpp.o")]
link.insert(link.index("-o"),str(obj))
link[link.index("-o")+1]=str(here/"observed-offline")
link=[str(here/"libpowercomm_app.a") if x=="framework/app/libpowercomm_app.a" else x for x in link]
subprocess.run(link,cwd=build,check=True)
