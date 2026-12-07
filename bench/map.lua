local m = {}
local i = 0
while i < 200000 do
  m["k" .. i % 5000] = i
  i = i + 1
end
local hits = 0
i = 0
while i < 200000 do
  if m["k" .. i % 7000] ~= nil then hits = hits + 1 end
  i = i + 1
end
local sum = 0
for k, v in pairs(m) do sum = sum + v end
print(hits, sum)
