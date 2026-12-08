pico-8 cartridge // http://www.pico-8.com
version 42
__lua__
-- ghosting test: the same thin
-- text in six colours on black.
-- nothing moves, so the picture
-- is uploaded only once.

cols={7,8,11,12,10,3}
names={"white","red","green","blue","yellow","dark green"}

function _draw()
 cls(0)
 for i=1,#cols do
  local y=2+(i-1)*20
  print("panel: 128x128 icnd2153",2,y,cols[i])
  print(names[i].." 0123456789",2,y+8,cols[i])
 end
end
