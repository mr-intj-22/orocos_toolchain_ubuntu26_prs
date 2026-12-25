-- Test of the Deployer's XML kick-start (load, configure, connect, start).
--
--   rttlua-gnulinux deploy_xml_test.lua <path to pipeline.xml>

require "rttlib"
rttlib.color = false

local pass, fail = 0, 0
local function check(ok, what)
   if ok then pass = pass + 1 else fail = fail + 1 end
   print((ok and "PASS  " or "FAIL  ") .. what)
end
local function sleep(s) os.execute("sleep " .. s) end
local function near(a, b) return math.abs(a - b) < 1e-9 end

local xml = arg and arg[1] or "pipeline.xml"
local depl = rtt.getTC():getPeer("Deployer")

print("== XML deployment")
check(depl:kickStart(xml), "kickStart('pipeline.xml')")
local producer, processor, consumer =
   depl:getPeer("producer"), depl:getPeer("processor"), depl:getPeer("consumer")
check(producer ~= nil and processor ~= nil and consumer ~= nil, "three components were created")
check(producer:isRunning() and processor:isRunning() and consumer:isRunning(),
      "AutoConf + AutoStart: all three are running")
check(near(producer:getPeriod(), 0.01), "Activity section applied (period 10 ms)")
check(near(producer:getProperty("step"):get(), 2) and producer:getProperty("label"):get() == "xml"
      and near(processor:getProperty("gain"):get(), 5), "Properties section applied")
sleep(0.5)
producer:stop()
sleep(0.2)
local n = producer:getAttribute("cycles"):get()
check(n >= 20 and n <= 80, "producer ran periodically (" .. n .. " cycles in 0.5 s)")
check(consumer:count() == n, "Ports section connected the pipeline: consumer received all " .. n)
-- last value = n * step(2) * gain(5)
check(near(consumer:last(), n * 10), "last value is cycles x step 2 x gain 5")
check(consumer:lastText() == "XML:" .. n, "text path connected too ('XML:" .. n .. "')")
check(near(consumer:askProcessor(3), 15), "Peers section applied: consumer can call processor")
depl:kickOutAll()
-- getPeer raises an error for an unknown peer
check(not pcall(function() return depl:getPeer("producer") end), "kickOutAll() unloads everything")

print(string.format("SUMMARY %d passed, %d failed", pass, fail))
os.exit(fail)
