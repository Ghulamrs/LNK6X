// dss runbp.js <ccxml> <program.out> : a breakpoint on a source line from the image's .debug_line, then run; the PC at the stop.
importPackage(Packages.com.ti.debug.engine.scripting);
importPackage(Packages.com.ti.ccstudio.scripting.environment);
importPackage(Packages.java.lang);
var env = ScriptingEnvironment.instance();
env.traceSetConsoleLevel(TraceLevel.WARNING);
env.setScriptTimeout(300000);
var server = env.getServer("DebugServer.1");
server.setConfig(arguments[0]);
var session = server.openSession(".*");
session.target.connect();
session.memory.loadProgram(arguments[1]);
var how = "";
try { var b = session.breakpoint.add(arguments[2], parseInt(arguments[3])); how = "add(file,line) -> " + b; }
catch (e) { how = "add(file,line) refused: " + e; try { var b2 = session.breakpoint.add("main"); how += "; add(main) -> " + b2; } catch (e2) { how += "; add(main) refused: " + e2; } }
var t0 = System.currentTimeMillis();
session.target.run();
var pc = session.expression.evaluate("PC");
var mainAt = -1; try { mainAt = session.symbol.getAddress("main"); } catch (e) { }
print("BP " + how);
print("STOP pc=0x" + Long.toHexString(pc) + " main=0x" + Long.toHexString(mainAt) + " halted=" + session.target.isHalted() + " wall_ms=" + (System.currentTimeMillis() - t0));
try { session.target.run(); print("AFTER pc=0x" + Long.toHexString(session.expression.evaluate("PC")) + " a4=" + session.expression.evaluate("A4")); } catch (e) { print("AFTER refused: " + e); }
session.target.disconnect(); session.terminate(); server.stop();
