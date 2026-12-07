local function point(x, y) return {x = x, y = y} end
local acc = point(0, 0)
local i = 0
while i < 300000 do
  local p = point(i, i * 2)
  acc.x = acc.x + p.x
  acc.y = acc.y + p.y
  i = i + 1
end
print(acc.x, acc.y)
