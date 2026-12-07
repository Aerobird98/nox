local parts = {}
local i = 0
while i < 100000 do
  parts[#parts + 1] = tostring(i)
  i = i + 1
end
local joined = table.concat(parts, ",")
local back = {}
for piece in string.gmatch(joined, "[^,]+") do back[#back + 1] = piece end
local s = ""
i = 0
while i < 20000 do
  s = s .. "x"
  i = i + 1
end
print(#joined, #back, #s)
