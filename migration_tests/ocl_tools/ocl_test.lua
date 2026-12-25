-- Functional test of the OCL tools and RTT plugins, driven from rttlua.
--
--   rttlua-gnulinux ocl_test.lua
--
-- Every check prints one PASS/FAIL line. The exit code is the number of
-- failed checks. Uses the mig_test components (three_components/) and the
-- OCL HelloWorld, Timer and FileReporting components.

require "rttlib"
rttlib.color = false

local pass, fail = 0, 0
local function check(ok, what)
   if ok then pass = pass + 1 else fail = fail + 1 end
   print((ok and "PASS  " or "FAIL  ") .. what)
end
local function section(s) print("== " .. s) end
local function sleep(s) os.execute("sleep " .. s) end
local function waitfor(cond, timeout)
   for _ = 1, (timeout or 5) * 20 do
      if cond() then return true end
      sleep(0.05)
   end
   return cond()
end
-- basic types come back as plain Lua values, others as rtt Variables
local function val(v) if type(v) == "userdata" then return v:tolua() end return v end
local function near(a, b) return math.abs(a - b) < 1e-9 end
local function readfile(name)
   local f = io.open(name, "r")
   if not f then return nil end
   local s = f:read("*a"); f:close()
   return s
end
local function writefile(name, text)
   local f = assert(io.open(name, "w")); f:write(text); f:close()
end

local tc = rtt.getTC()
local depl = tc:getPeer("Deployer")

section("1. Deployer: import and component loading")
check(depl:import("ocl"), "import('ocl')")
check(depl:import("mig_test"), "import('mig_test')")
check(depl:loadComponent("producer", "MigTest::Producer"), "load MigTest::Producer")
check(depl:loadComponent("processor", "MigTest::Processor"), "load MigTest::Processor")
check(depl:loadComponent("consumer", "MigTest::Consumer"), "load MigTest::Consumer")
check(not depl:loadComponent("nothing", "MigTest::DoesNotExist"), "unknown component type is refused")
local producer, processor, consumer =
   depl:getPeer("producer"), depl:getPeer("processor"), depl:getPeer("consumer")

section("2. Deployer: connections, life cycle, in-process data flow")
local cp = rtt.Variable("ConnPolicy")
cp.type = 1      -- buffered
cp.size = 64
check(depl:connect("producer.value", "processor.in", cp), "connect producer.value -> processor.in")
check(depl:connect("processor.out", "consumer.in", cp), "connect processor.out -> consumer.in")
check(depl:connect("producer.text", "processor.text_in", cp), "connect text ports")
check(depl:connect("processor.text_out", "consumer.text_in", cp), "connect text ports (2)")
check(depl:connectPeers("consumer", "processor"), "connectPeers(consumer, processor)")
check(producer:configure() and producer:start(), "producer configure + start")
check(processor:start() and consumer:start(), "processor and consumer start")
check(producer:produce(10) == 10, "producer.produce(10)")
check(waitfor(function() return consumer:count() == 10 end), "consumer received 10 samples")
check(near(consumer:sum(), 2 * 55), "sum is 110 (gain 2)")
check(consumer:lastText() == "SAMPLE:10", "text sample is 'SAMPLE:10'")
check(near(consumer:askProcessor(21), 42), "consumer.askProcessor(21) == 42 via peer")

section("3. Lua: properties, attributes, ports")
local gain = processor:getProperty("gain")
gain:set(4)
check(near(processor:scale(2.5), 10), "property set from Lua is used by the component")
check(processor:getAttribute("processed"):get() == 10, "attribute 'processed' reads 10")
local tap = rtt.InputPort("double")
tc:addPort(tap, "tap", "tap on processor.out")
check(depl:connect("processor.out", tc:getName() .. ".tap", cp), "connect processor.out -> lua.tap")
producer:reset()
producer:produce(2)
local got = {}
waitfor(function()
   local fs, v = tap:read()
   if fs == "NewData" then got[#got + 1] = val(v) end
   return #got == 2
end)
check(#got == 2 and near(got[1], 4) and near(got[2], 8), "Lua input port received 4 and 8")
local out = rtt.OutputPort("double")
tc:addPort(out, "feed", "feeds processor.in")
check(depl:connect(tc:getName() .. ".feed", "processor.in", cp), "connect lua.feed -> processor.in")
consumer:reset()
out:write(1.25)
check(waitfor(function() return consumer:count() == 1 end) and near(consumer:last(), 5),
      "value written from a Lua output port arrives scaled (5)")

section("4. Marshalling plugin (property files)")
check(depl:loadService("processor", "marshalling"), "loadService('processor', 'marshalling')")
local marsh = processor:provides("marshalling")
os.remove("processor.cpf")
check(marsh:writeProperties("processor.cpf"), "writeProperties")
local cpf = readfile("processor.cpf")
check(cpf ~= nil and cpf:find("gain", 1, true) ~= nil and cpf:find("<value>4</value>", 1, true) ~= nil,
      "property file contains gain = 4")
gain:set(99)
check(marsh:readProperties("processor.cpf") and near(gain:get(), 4), "readProperties restores gain = 4")

section("5. Scripting plugin (programs and state machines)")
check(depl:loadService("processor", "scripting"), "loadService('processor', 'scripting')")
check(processor:stop(), "processor stopped (activities can only change while stopped)")
check(depl:setActivity("processor", 0.01, 0, rtt.globals.ORO_SCHED_OTHER), "give processor a 10 ms periodic activity")
check(processor:start(), "processor restarted")
local scripting = processor:provides("scripting")
check(scripting:eval("gain = 6.0") and near(gain:get(), 6), "eval('gain = 6.0')")
writefile("prog.ops", [[
program setup {
   var double r = scale(2.0)
   gain = r + 1.0
   processed = 77
}
]])
check(scripting:loadPrograms("prog.ops"), "loadPrograms")
check(scripting:startProgram("setup"), "startProgram('setup')")
check(waitfor(function() return processor:getAttribute("processed"):get() == 77 end)
      and near(gain:get(), 13), "program ran: gain = scale(2)+1 = 13, processed = 77")
writefile("machine.osd", [[
StateMachine Supervisor {
   initial state INIT {
      transitions { select RUN }
   }
   state RUN {
      entry { gain = 7.0 }
      transitions { if processed > 100 then select DONE }
   }
   final state DONE {
      entry { gain = 1.0 }
   }
}
RootMachine Supervisor sup
]])
check(scripting:loadStateMachines("machine.osd"), "loadStateMachines")
check(scripting:activateStateMachine("sup") and scripting:startStateMachine("sup"),
      "activate + start state machine")
check(waitfor(function() return scripting:getStateMachineState("sup") == "RUN" end)
      and near(gain:get(), 7), "state machine reached RUN (entry set gain = 7)")
processor:getAttribute("processed"):set(101)
check(waitfor(function() return scripting:getStateMachineState("sup") == "DONE" end)
      and near(gain:get(), 1), "guard fired: state DONE (entry set gain = 1)")
check(not scripting:loadPrograms("does_not_exist.ops"), "loading a missing script fails cleanly")

section("6. OCL HelloWorld component")
check(depl:loadComponent("hello", "OCL::HelloWorld"), "load OCL::HelloWorld")
local hello = depl:getPeer("hello")
check(hello:the_method() == "Hello World", "hello.the_method() == 'Hello World'")
check(hello:getProperty("the_property"):get() == "Hello Property", "hello.the_property")
check(hello:configure() and hello:start(), "hello configure + start")
check(hello:the_command("World") == true, "hello.the_command('World') succeeds")
check(hello:the_command("Mars") == false, "hello.the_command('Mars') is rejected")

section("7. OCL Timer component")
check(depl:loadComponent("timer", "OCL::TimerComponent"), "load OCL::TimerComponent")
local timer = depl:getPeer("timer")
local ticks = rtt.InputPort("int")
tc:addPort(ticks, "ticks", "timer events")
check(depl:connect("timer.timeout", tc:getName() .. ".ticks", cp), "connect timer.timeout -> lua.ticks")
check(timer:configure() and timer:start(), "timer configure + start")
check(timer:startTimer(1, 0.05), "startTimer(1, 50 ms)")
check(timer:isArmed(1), "timer 1 is armed")
sleep(0.6)
check(timer:killTimer(1) and not timer:isArmed(1), "killTimer(1)")
local n, id = 0, nil
while true do
   local fs, v = ticks:read()
   if fs ~= "NewData" then break end
   n = n + 1; id = val(v)
end
check(n >= 6 and n <= 14 and id == 1, "about 12 timeouts of timer 1 in 0.6 s (got " .. n .. ")")

section("8. OCL FileReporting component")
check(depl:loadComponent("reporter", "OCL::FileReporting"), "load OCL::FileReporting")
local reporter = depl:getPeer("reporter")
os.remove("report.dat")
reporter:getProperty("ReportFile"):set("report.dat")
check(depl:addPeer("reporter", "producer"), "addPeer(reporter, producer)")
check(reporter:reportPort("producer", "value"), "reportPort(producer.value)")
check(depl:setActivity("reporter", 0.01, 0, rtt.globals.ORO_SCHED_OTHER), "reporter gets a periodic activity")
check(reporter:configure() and reporter:start(), "reporter configure + start")
producer:reset()
for _ = 1, 5 do producer:produce(1); sleep(0.05) end
sleep(0.2)
check(reporter:stop() and reporter:cleanup(), "reporter stop + cleanup")
local rep = readfile("report.dat") or ""
local rows = 0
for _ in rep:gmatch("[^\n]+") do rows = rows + 1 end
check(rep:find("producer.value", 1, true) ~= nil, "report file has a 'producer.value' column")
check(rows >= 5, "report file has data rows (got " .. rows .. " lines)")

section("9. Deployer: shutdown")
check(depl:stopComponents() ~= false, "stopComponents()")
check(depl:unloadComponent("hello"), "unloadComponent('hello')")
check(depl:getPeer("producer"):isRunning() == false, "producer is stopped")

print(string.format("SUMMARY %d passed, %d failed", pass, fail))
os.exit(fail)
