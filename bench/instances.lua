-- Short-lived objects with methods: every step makes two vectors and calls
-- their methods, a class built on a metatable.
local Vector = {}
Vector.__index = Vector
function Vector.new(x, y) return setmetatable({x = x, y = y}, Vector) end
function Vector:plus(other) return Vector.new(self.x + other.x, self.y + other.y) end
function Vector:dot(other) return self.x * other.x + self.y * other.y end
function Vector:scale(k) self.x = self.x * k; self.y = self.y * k; return self end

local sum = 0
local unit = Vector.new(1, 1)
local i = 0
while i < 300000 do
  local v = Vector.new(i, 1):plus(unit):scale(2)
  sum = sum + v:dot(unit)
  i = i + 1
end
print(sum)
