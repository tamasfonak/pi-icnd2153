pico-8 cartridge // http://www.pico-8.com
version 42
__lua__
-- led panel demo
-- four scenes, ten seconds each
-- (z or x: next scene)

ramp={1,2,8,14,15,7,15,14,8,2,1,0}
cv={{-1,-1,-1},{1,-1,-1},{1,1,-1},
 {-1,1,-1},{-1,-1,1},{1,-1,1},
 {1,1,1},{-1,1,1}}
ce={{1,2},{2,3},{3,4},{4,1},
 {5,6},{6,7},{7,8},{8,5},
 {1,5},{2,6},{3,7},{4,8}}
msgs={
 "boot: raspberry pi 3b+",
 "panel: 128x128 icnd2153",
 "clock: hardware pwm+dma",
 "gclk: 7.81 mhz",
 "scan: 1/32, 4 groups",
 "regs: set 2",
 "pico-8 ready.",
 "",
 "> run demo"}
msg="   hello from the led panel!   icnd2153 + raspberry pi + pico-8   "

scene=1
st=0
fr=0
stars={}

function _init()
 for i=1,90 do
  add(stars,{x=rnd(2)-1,y=rnd(2)-1,z=rnd(1)})
 end
end

function _update()
 fr+=1
 st+=1
 if st>300 or btnp(4) or btnp(5) then
  st=0
  scene=scene%4+1
 end
end

function _draw()
 if scene==1 then
  plasma()
 elseif scene==2 then
  space()
 elseif scene==3 then
  tunnel()
 else
  term()
 end
 if scene<4 then scroller() end
end

-- scene 1: plasma in 2x2 blocks
function plasma()
 local t=time()
 local sx={}
 local sy={}
 for i=0,63 do
  sx[i]=sin(i/37+t/5)*2
  sy[i]=sin(i/29-t/7)*2
 end
 for y=0,63 do
  local b=sy[y]
  for x=0,63 do
   local v=sx[x]+b+sin((x+y)/53+t/3)*2
   local c=ramp[flr(v+6)%12+1]
   rectfill(x*2,y*2,x*2+1,y*2+1,c)
  end
 end
end

-- scene 2: starfield and cube
function space()
 cls(0)
 for s in all(stars) do
  s.z-=0.012
  if s.z<=0.02 then
   s.x=rnd(2)-1
   s.y=rnd(2)-1
   s.z=1
  end
  local px=64+s.x/s.z*64
  local py=64+s.y/s.z*64
  if px>=0 and px<128 and py>=0 and py<128 then
   local c=5
   if s.z<0.6 then c=6 end
   if s.z<0.3 then c=7 end
   pset(px,py,c)
  end
 end
 cube(time()/6)
 print("pico-8 on icnd2153",28,4,12)
end

function cube(a)
 local p={}
 local b=a*0.7
 for i=1,8 do
  local v=cv[i]
  local x2=v[1]*cos(a)-v[3]*sin(a)
  local z2=v[1]*sin(a)+v[3]*cos(a)
  local y2=v[2]*cos(b)-z2*sin(b)
  local z3=v[2]*sin(b)+z2*cos(b)
  local d=3/(z3+4)
  p[i]={64+x2*d*22,60+y2*d*22}
 end
 for i=1,12 do
  local e=ce[i]
  local p1=p[e[1]]
  local p2=p[e[2]]
  line(p1[1],p1[2],p2[1],p2[2],8+i%8)
 end
end

-- scene 3: tunnel of rings
function tunnel()
 cls(1)
 local t=time()
 for i=14,1,-1 do
  local r=((i+t*3)%14)*6+2
  local k=r/90
  local cx=64+sin(t/4+k)*20*(1-k)
  local cy=64+cos(t/5+k)*20*(1-k)
  local c=8+i%8
  circ(cx,cy,r,c)
  circ(cx,cy,r+1,c)
 end
end

-- scene 4: typed terminal text
function term()
 cls(0)
 local n=flr(st*0.7)
 local y=2
 local lx=2
 local ly=2
 for i=1,#msgs do
  if n<=0 then break end
  local m=msgs[i]
  local s=sub(m,1,n)
  print(s,2,y,11)
  lx=2+#s*4
  ly=y
  n-=#m+6
  y+=8
 end
 if fr%16<8 then
  rectfill(lx,ly,lx+3,ly+4,11)
 end
end

-- big wavy text along the bottom
function scroller()
 local w=#msg*8
 local off=flr(fr*1.5)%w
 for i=1,#msg do
  local x=(i-1)*8-off
  if x<-8 then x+=w end
  if x>-8 and x<128 then
   local y=110+sin(x/64+time()/2)*6
   local ch=sub(msg,i,i)
   print("\^w\^t"..ch,x+1,y+1,0)
   print("\^w\^t"..ch,x,y,10)
  end
 end
end
