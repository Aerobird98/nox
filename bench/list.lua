local items = {}
local i = 0
while i < 300000 do
  items[#items + 1] = (i * 7919) % 100003
  i = i + 1
end
local total = 0
for round = 1, 5 do
  for _, x in ipairs(items) do total = total + x end
end
table.sort(items)
print(total, items[1], items[#items])
