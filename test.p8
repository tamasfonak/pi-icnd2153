pico-8 cartridge // http://www.pico-8.com
version 42
__lua__
-- panel test: the 16 colours,
-- edges, corners and motion
t=0

function _update()
 t=(t+1)%3600
end

function _draw()
 cls(0)
 -- 4x4 colour swatches with
 -- their palette numbers
 for i=0,15 do
  local x=4+(i%4)*30
  local y=4+flr(i/4)*24
  rectfill(x,y,x+29,y+23,i)
  local c=7
  if i==6 or i==7 or i==9
   or i==10 or i==11 or i==12
   or i==14 or i==15 then
   c=0
  end
  print(i,x+2,y+2,c)
 end
 -- white frame on the outermost
 -- pixels of the screen
 rect(0,0,127,127,7)
 -- corners: top-left red,
 -- top-right green, bottom-left
 -- blue, bottom-right yellow
 rectfill(0,0,2,2,8)
 rectfill(125,0,127,2,11)
 rectfill(0,125,2,127,12)
 rectfill(125,125,127,127,10)
 -- text, frame counter and a
 -- bar moving 2 pixels a frame
 print("pico-8 test",4,104,7)
 print(t,100,104,6)
 rectfill(4,114,123,121,1)
 local bx=4+(t*2)%112
 rectfill(bx,114,bx+7,121,7)
end
