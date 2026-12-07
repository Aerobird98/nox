local function counter()
  local n = 0
  return function() n = n + 1; return n end
end
local total = 0
local i = 0
while i < 2000 do
  local c = counter()
  local j = 0
  while j < 500 do total = total + c(); j = j + 1 end
  i = i + 1
end
print(total)
