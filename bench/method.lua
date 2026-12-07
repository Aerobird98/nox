-- Method calls on long-lived objects: a counter and a toggle called in a
-- hot loop through `object:name(...)`, classes built on metatables.
local Counter = {}
Counter.__index = Counter
function Counter.new() return setmetatable({count = 0}, Counter) end
function Counter:add(n) self.count = self.count + n; return self end
function Counter:get() return self.count end

local Toggle = {}
Toggle.__index = Toggle
function Toggle.new(state) return setmetatable({state = state}, Toggle) end
function Toggle:flip() self.state = not self.state; return self end
function Toggle:value() return self.state end

local counter = Counter.new()
local toggle = Toggle.new(true)
local on = 0
local i = 0
while i < 1000000 do
  counter:add(i):add(1)
  if toggle:flip():value() then on = on + 1 end
  i = i + 1
end
print(counter:get(), on)
