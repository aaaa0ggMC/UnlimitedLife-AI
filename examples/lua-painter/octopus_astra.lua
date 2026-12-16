-- Rainforest portrait, in opaque laid colour and transparent glazes.
local W,H = 372,517
local floor,sqrt,cos,sin,pi = math.floor,math.sqrt,math.cos,math.sin,math.pi
local function round(x) return floor(x+.5) end
local seed=13579
local function rnd()
    seed=seed*48271%2147483647
    return seed/2147483647
end
local function ink(c,a)
    color(rgba(floor(c/65536),floor(c/256)%256,c%256,a or 255))
end
local function pen(r,c,a)
    brush{radius=r,shape='Circle',blend='AlphaOver',spacing=1}
    ink(c,a)
end
local function mix(a,b,t)
    local function channel(k)
        local v=floor(a/k)%256
        return round(v+(floor(b/k)%256-v)*t)*k
    end
    return channel(65536)+channel(256)+channel(1)
end
local function ramp(stops,u)
    for i=3,#stops,2 do
        if u<=stops[i] then return mix(stops[i-1],stops[i+1],math.max(0,(u-stops[i-2])/(stops[i]-stops[i-2]))) end
    end
    return stops[#stops]
end
local function block(c,p,a)
    pen(0,c,a)
    local v={}
    for i=1,#p,2 do v[#v+1]={p[i],p[i+1]} end
    polygon(v,true)
    polyline(v,true)
end
local function arc(c,r,a,x,y,u,v,s,t,w,h)
    pen(r,c,a)
    cubic_bezier({x,y},{u,v},{s,t},{w,h})
end
local function mist(x,y,r,c,a)
    brush{shape='SoftCircle',hardness=0,radius=r,blend='AlphaOver'}
    ink(c,a)
    stamp(x,y)
end
local function feather(c,r,a,x,y,u,v,s,t,w,h)
    with_brush({shape='SoftCircle',hardness=0,radius=r,spacing=2,blend='AlphaOver'},function()
        ink(c,a)
        cubic_bezier({x,y},{u,v},{s,t},{w,h})
    end)
end
-- Almond-shaped pools of colour. Build up a soft rim in dilute passes.
local function wash(x,y,rx,ry,c,opacity,tilt)
    local n=math.min(36,math.max(6,round(math.max(rx,ry)/2)))
    pen(0,c,round(255*(1-(1-opacity)^((tilt and .78 or .52)/n))))
    for i=n,1,-1 do
        local f=(i-.3)/n
        if tilt then
            local p={}
            for j=1,44 do
                local dx=cos(j*pi/22)*rx*f
                p[j]={round(x+dx),round(y+sin(j*pi/22)*ry*f+tilt*dx)}
            end
            polygon(p,true)
        else ellipse(x,y,round(rx*f),round(ry*f),true) end
    end
end
local function glazes(list) for _,g in ipairs(list) do wash(table.unpack(g)) end end

layer('Canopy',function()
    fill_rect(0,0,W,H,hex('#324c0d'))
    gradient_v(0,0,W,390,hex('#4d6809'),hex('#172209'))
    local function leaf(x,y,u,v,s,t,w,h,r,c,light)
        with_brush({shape='SoftCircle',hardness=.17,radius=r+2,spacing=2,blend='AlphaOver'},function()
            ink(c,130)
            cubic_bezier({x,y},{u,v},{s,t},{w,h})
            radius(r)
            ink(light,48)
            cubic_bezier({x-1,y},{u-2,v},{s-2,t},{w-1,h})
        end)
    end
    for i=1,36 do
        local x=14+rnd()*342
        local dx=math.max(10-x,math.min(360-x,(rnd()-.5)*142))
        leaf(round(x),10,round(x+dx),31,round(x+dx),95,180,140,round(1+rnd()*5),mix(0x182803,0x77920d,rnd()),0xa7c92d)
    end
    block(0x152508,{74,0,156,0,133,43,62,39})
    for i=1,12 do
        local x=round(71+rnd()*92)
        arc(0x769452,1,35,x,2,x+11,21,x-30,23,x-29,48)
    end
    block(0x95bb00,{0,0,50,0,29,16,10,11})
    leaf(8,8,20,41,67,57,82,96,5,0x536c03,0x729d06)
    leaf(8,28,36,18,69,35,115,52,2,0x829707,0xc1d929)
    leaf(20,8,25,36,17,89,23,121,5,0x9eb708,0xdaee12)
    leaf(116,4,138,10,158,20,172,52,2,0xd8df20,0xedfa48)
    for i=1,11 do
        local x=210+13*i
        leaf(x,7,math.min(362,x+35),40,math.min(355,x+85),52,362,130+i*5,round(2+rnd()*3),mix(0x587901,0xa7c600,rnd()),0xbada11)
    end
    leaf(347,15,365,63,306,99,327,183,5,0x516d07,0x739419)
    leaf(323,8,348,42,357,83,363,119,5,0x8fad00,0xd2eb0a)
    block(0x92b600,{371,69,340,145,333,193,371,113})
    leaf(365,91,365,109,340,136,338,159,4,0x98b900,0xc5e107)
    leaf(37,8,42,41,30,85,35,123,5,0x87a616,0xb6c414)
    leaf(49,30,52,50,56,82,57,93,5,0x577503,0x819813)
    leaf(279,7,310,32,328,51,349,99,5,0x445b06,0x709103)
    leaf(312,7,338,24,345,42,357,73,5,0x91a905,0xc3dd11)
    leaf(364,10,357,55,325,92,331,146,4,0x4e7207,0x699408)
    block(0x5f7c12,{0,0,12,0,14,113,0,126})
    block(0x96af57,{0,0,12,8,16,39,0,22})
    block(0xacc307,{17,0,24,0,23,98,16,121})
    leaf(24,8,21,36,22,80,19,111,4,0xbcd30c,0xdfee26)
    arc(0xceeb31,1,130,1,29,33,17,63,33,98,50)
    arc(0x829b0f,3,220,31,14,36,41,45,72,42,100)
    block(0x658545,{0,108,23,98,45,111,0,144})
    block(0x426225,{0,151,19,144,60,322,0,305})
    block(0x314811,{0,229,51,281,38,323,0,306})
    arc(0x83994d,1,155,1,301,21,311,44,321,66,322)
    block(0x88a809,{361,0,371,0,371,51,365,38})
    block(0x425c0f,{371,119,357,162,363,245,371,233})
    arc(0x9bb63e,1,160,347,177,357,194,362,203,370,208)
    arc(0xe8f5a1,1,185,348,246,356,244,364,242,370,241)
    block(0xadc902,{371,72,343,143,354,158,371,119})
    leaf(367,97,367,119,353,133,348,149,3,0xa1c211,0xdaf007)
    block(0x587441,{0,303,85,334,103,362,0,342})
    for i=1,9 do
        local x=round(311+55*rnd())
        leaf(x,370,x-45,330,math.min(365,x+15),294,365,round(265+100*rnd()),3,0x334811,0x759335)
    end
    leaf(320,362,326,348,334,325,368,321,3,0x476129,0xc3d07b)
    leaf(321,378,329,364,353,356,366,353,4,0x415b24,0x718244)
    block(0xa6bb09,{337,329,344,289,355,272,371,266,371,292,361,316,363,281})
    arc(0xf4ff9e,2,185,349,277,357,272,363,268,369,269)
    feather(0xd0e577,4,53,7,7,19,28,23,27,27,38)
    feather(0x3b5e04,4,64,36,30,44,14,48,10,59,5)
    feather(0x678d27,6,48,66,9,36,41,54,58,70,76)
    feather(0x7ca713,5,60,38,37,31,52,35,76,40,91)
    feather(0x4a6c15,5,70,247,9,290,40,311,56,338,115)
    feather(0x9eb713,4,66,298,8,321,24,348,75,364,108)
    feather(0x85a756,4,65,365,329,350,329,332,338,323,363)
    feather(0x98aa43,4,58,309,346,316,354,321,361,324,371)
    feather(0xb1ce6b,4,43,5,328,27,336,41,343,61,343)
    breakpoint('Backlit leaves')
end)

layer('Pipe and chest',function()
    gradient_v(0,337,95,78,hex('#aaac83'),hex('#2a1609'))
    block(0x302e16,{0,349,90,355,83,392,0,416})
    glazes{{13,380,13,35,0x803626,.94},{41,387,40,29,0x190f05,.83}}
    block(0x647f54,{0,307,48,321,72,354,0,337})
    arc(0x304521,1,130,12,321,13,327,16,333,16,336)
    arc(0x304521,2,135,30,332,32,334,33,339,35,342)
    arc(0xd4d4af,3,160,3,340,25,344,48,342,72,345)
    arc(0xb07554,1,255,1,348,11,364,12,396,1,411)
    arc(0xead5aa,0,255,0,346,6,354,9,372,9,383)
    gradient_v(69,320,222,197,hex('#0e1907'),hex('#789c69'))
    glazes{{238,468,51,46,0x9bd48c,.83},{164,482,65,34,0x466537,.84},
        {185,405,123,95,0x111f0b,.99},{210,463,38,52,0x192810,.97,-.2},
        {238,482,14,34,0x203318,.83},{115,420,63,66,0x0d1809,.99},
        {263,416,43,57,0x0d1809,.99},{268,485,19,28,0xcaf2b0,.88,.1}}
    glazes{{168,494,34,22,0x9ec489,.88},{264,463,26,25,0x83b36b,.95},
        {256,492,14,24,0x94b97f,.92},{112,454,29,29,0x63854a,.76}}
    glazes{{107,467,21,28,0x668447,.92},{185,479,18,37,0x699353,.84},
        {259,493,22,23,0xb9d69e,.96},{264,467,23,22,0x769f5f,.85},
        {223,507,21,9,0x1d2a10,.99},{45,358,37,11,0x839568,.63}}
    feather(0xe1b798,3,62,3,351,13,369,12,389,4,406)
    feather(0xbfc4a0,6,65,6,341,29,346,44,343,70,348)
    feather(0x69744e,7,43,9,349,29,351,42,350,75,353)
    breakpoint('Metal and reflected green')
end)

layer('Polo',function()
    block(0xd23600,{0,414,34,401,61,373,77,367,69,407,100,459,154,516,0,516})
    block(0xff6904,{289,362,307,369,319,383,371,377,371,516,260,516,290,469})
    glazes{{13,439,12,31,0xff5c01,.6},{52,475,25,38,0x9d1d00,.92,-.2},
        {94,490,37,25,0x4c0c04,.96},{347,457,23,59,0xffa231,.95},
        {330,490,39,24,0xff7d16,.89},{340,391,29,11,0xffb14c,.84,-.15}}
    block(0x5a2e22,{77,492,91,488,107,516,90,516})
    block(0xa41300,{94,491,125,481,154,516,109,516})
    block(0xae2000,{315,516,357,498,348,516})
    block(0x351404,{36,402,59,372,77,365,85,440,66,454})
    block(0x270c04,{284,361,298,368,311,400,312,454,282,452})
    block(0xffac4c,{322,383,339,381,337,385,325,389})
    glazes{{20,415,19,19,0x841a00,.86},{54,464,17,31,0xff5303,.87},
        {82,499,18,17,0x681006,.79},{340,391,28,11,0xffa535,.87},
        {338,412,24,13,0xff9b3a,.82,.24},{359,461,11,53,0xff9216,.86}}
    breakpoint('Warm shirt underpainting')
end)

local function headWidth(y)
    return 180*sqrt(math.max(0,1-((y-204)/197)^2))
end
layer('Mantle silhouette',function()
    local greens={7,0xb4d89f,42,0xa1cf87,88,0x8cbb71,130,0x74a45d,180,0x628e48,
        231,0x668e4d,275,0x6a924d,315,0x5a7e40,364,0x34471f,401,0x243714}
    pen(0,0)
    for y=7,366 do
        local r=headWidth(y)
        ink(ramp(greens,y))
        line(round(181-r),y,round(181+r),y)
    end
    breakpoint('Rounded green silhouette')
end)

layer('Mantle light',function()
    glazes{{180,59,118,51,0xdff6ca,.96},{182,41,66,30,0xf6ffde,.78},
        {212,91,92,66,0xcbe3c4,.83},{275,64,38,29,0xdcf1cc,.89,.55},
        {283,128,59,66,0xa3d688,.8},{322,167,35,74,0xa3ce80,.64},
        {42,194,41,107,0x405929,.86},{74,216,74,121,0x455b2d,.88},
        {100,304,56,65,0x343e19,.95},{71,297,42,37,0x594a2c,.63},
        {311,281,38,52,0x6e5328,.94,.08},{289,316,38,38,0x764a1e,.86},
        {196,290,89,85,0x94c87d,.76},{203,310,49,58,0xb9de9d,.58},
        {145,309,50,42,0x75a455,.7},{253,297,45,38,0x8cb966,.89}}
    for _,x in ipairs{112,259} do
        wash(x,213,63,63,0x2a3817,.94)
        wash(x,200,62,40,0x2c3b19,.92)
        wash(x,220,52,49,0x101905,.93)
    end
    glazes{{108,160,55,19,0xace88a,.76,-.26},{135,159,40,18,0xc3deab,.46,.15},
        {267,161,58,18,0xbbe89a,.82,.28},{247,158,29,16,0xe0f4ce,.52,-.1},
        {270,266,40,15,0xaede86,.87,-.25},{96,260,41,22,0x7fb55a,.56,.51},
        {18,213,17,73,0x394d23,.82},{49,287,29,57,0x433c1e,.72,-.1},
        {71,324,30,45,0x302d10,.85},{90,123,65,35,0x92c975,.56},
        {312,107,28,39,0xc5e690,.52},{343,156,13,39,0xc4db86,.55},
        {220,240,29,48,0x8abb6d,.72},{284,260,30,25,0x9ac877,.7},
        {204,100,42,34,0xc1e4b8,.48},{56,159,27,28,0x56773c,.57},
        {268,269,25,7,0xd9eca3,.58,-.22},{178,279,58,29,0x679451,.53},
        {195,298,24,19,0xb0d699,.73},{118,300,28,41,0x608b50,.69},
        {218,66,56,62,0xe0f4d8,.68},{274,70,34,40,0xc1dfa4,.56},
        {147,129,25,36,0xa2c580,.51},{73,187,20,30,0x89b962,.74,-.76},
        {122,179,44,14,0x799e4c,.46},{290,184,33,16,0x98cc71,.84,.51},
        {242,179,43,12,0x5e8041,.57},{67,243,17,39,0x749a50,.83},
        {21,236,21,81,0x3d5126,.84},{347,245,13,42,0x585925,.79},
        {264,283,38,16,0x56722d,.91},{297,271,23,20,0x81a652,.71},
        {145,295,32,48,0x669442,.51},{26,294,12,33,0x564b30,.74}}
    feather(0x8bb967,11,35,72,177,93,151,119,151,145,162)
    feather(0x92c379,10,30,227,160,253,148,284,161,306,184)
    feather(0x456128,9,31,83,182,101,169,132,170,146,184)
    feather(0x435f26,8,32,226,181,245,167,275,171,290,186)
    feather(0x94c671,6,39,250,271,268,277,287,266,298,249)
    feather(0x567c40,6,34,122,275,141,268,146,254,153,240)
    feather(0x495d31,11,35,20,229,30,259,37,293,52,311)
    glazes{{197,291,20,30,0xadd096,.78},{195,321,13,20,0x608b4c,.67},
        {187,45,43,22,0xeafbd4,.65},{241,94,34,22,0xc8e9b9,.62},
        {314,291,21,41,0x746237,.69},{66,310,25,38,0x45512a,.74}}
    breakpoint('Skylight, brow ridges and sockets')
end)

-- Each arm has two splines: its centre and the changing cross-section.
local arms={
    {{290,117,9},{320,108,25},{355,100,26},{390,95,26},{411,84,25},{435,79,14},{447,80,2}},
    {{287,251,6},{317,259,23},{345,263,26},{389,267,24},{416,280,28},{440,295,22},{455,303,3}},
    {{288,163,6},{322,156,25},{361,153,30},{397,153,28},{434,148,26},{472,133,24},{489,129,19},{498,131,3}},
    {{284,210,6},{321,211,25},{365,212,31},{406,212,28},{437,216,25},{470,228,21},{491,229,20},{501,228,12},{504,227,2}}
}
local function section(path,y)
    for i=2,#path do
        local a,b=path[i-1],path[i]
        if y<=b[1] then
            local t=(y-a[1])/(b[1]-a[1])
            local function smooth(k)
                local l,r=path[math.max(1,i-2)],path[math.min(#path,i+1)]
                return a[k]+t*(b[k]-a[k])+t*(1-t)*((1-t)*(a[k]-(l[k]+b[k])/2)+t*(b[k]-(r[k]+a[k])/2))
            end
            return smooth(2),smooth(3)
        end
    end
end
local function arm(path,tones)
    pen(0,0)
    for i=0,58 do
        local t=i/29-1
        local tone=ramp(tones,t)
        ink(tone)
        local p={}
        for y=335,path[#path][1] do
            local x,r=section(path,y)
            p[#p+1]={round(x+r*t),y}
        end
        for j=#p,1,-1 do p[#p+1]={p[j][1]+1,p[j][2]} end
        polygon(p,true)
        polyline(p,true)
        for y=295,334,5 do
            local x,r=section(path,y)
            local u,v=section(path,y+5)
            ink(tone,round(255*((y-294)/41)^3))
            line(round(x+r*t),y,round(u+v*t),y+5)
        end
    end
end
layer('Four arms',function()
    arm(arms[1],{-1,0x334721,-.5,0x5a7a42,0,0x52733a,.65,0x384f26,1,0x17230c})
    arm(arms[2],{-1,0x192d10,-.52,0x486834,.23,0x72954f,.75,0x779e5a,1,0x58703a})
    glazes{{106,307,38,50,0x668e50,.98},{260,310,38,42,0x87b46a,.95},
        {79,402,24,27,0x85a95e,.74},{85,441,28,29,0x18270c,.92},
        {293,403,19,30,0xc2e49b,.78,-.35},{285,447,37,32,0x192810,.96}}
    arm(arms[3],{-1,0x253a19,-.72,0x56763f,-.28,0x739a55,.48,0x6c974e,.87,0x537338,1,0x344b25})
    arm(arms[4],{-1,0x223415,-.64,0x527839,-.05,0x729e57,.57,0x7da65f,1,0x5c783a})
    glazes{{163,305,43,40,0x83b46a,.94},{212,309,44,51,0x9cce84,.98},
        {154,350,29,40,0x94c575,.9},{211,341,26,47,0x9cc981,.88},
        {140,448,25,47,0xa8d492,.86,.32},{133,461,10,24,0xc9e7b5,.68,.36},
        {227,452,23,44,0xb7dc98,.9},{230,456,12,25,0xe4ffcc,.86,-.23},
        {131,493,27,23,0x30491d,.94},{229,499,26,17,0x293912,.99},
        {212,480,12,29,0x2b401e,.88},{182,393,10,53,0x1a2e0e,.76},
        {120,413,10,32,0x172910,.86},{249,421,11,35,0x152710,.77},
        {78,425,17,18,0x608644,.58},{294,436,14,21,0x759f52,.79},
        {74,365,19,41,0x222b0e,.87},{98,360,20,34,0x6b904d,.66},
        {288,376,11,36,0x48602d,.76},{261,342,12,23,0x86ad62,.7},
        {118,363,8,33,0x415c2d,.47},{190,320,12,24,0x547837,.64},
        {216,424,21,23,0x9ecc7e,.73},{145,422,20,26,0x99c881,.75},
        {151,480,12,26,0x30471b,.84},{228,484,19,16,0x7ca557,.8},
        {291,451,21,14,0x1b290e,.84},{85,440,19,16,0x15220c,.89}}
    feather(0x32461d,7,45,80,327,73,346,77,379,67,394)
    feather(0x526f37,6,32,282,326,293,344,285,377,296,395)
    feather(0x476331,7,43,183,330,180,345,181,371,183,382)
    feather(0x415628,7,36,124,337,120,364,124,390,117,403)
    feather(0x44632e,6,46,242,341,244,370,240,397,244,404)
    feather(0x375227,9,47,112,474,107,461,128,433,125,408)
    feather(0x2f481f,8,52,196,441,208,462,208,477,210,490)
    feather(0x618c4a,9,46,218,490,228,493,238,494,244,485)
    feather(0x3c5222,7,36,217,498,223,503,238,502,243,496)
    breakpoint('Bent arms and reflected highlights')
end)

local function lens(x,y,r,c)
    for i=4,-4,-1 do
        local rr=r+i*.55
        ink(c,({8,23,48,84,133,169,196,219,255})[5-i])
        for j=math.ceil(y-rr),floor(y+rr) do
            local w=sqrt(rr^2-(j-y)^2)
            local cx=x+(r>30 and j*.036 or 0)
            line(math.ceil(cx-w),j,floor(cx+w),j)
        end
    end
end
local function eye(x,dir)
    with_offset(x,227,function()
        pen(0,0)
        lens(-.15,-.45,40.9,0x060608)
        lens(-.15,-.45,36.55,0xdfdfdc)
        wash(3,-11,34,27,0xffffff,.999)
        wash(1,-16,30,18,0xffffff,.98)
        wash(-20,18,12,11,0xc5c5bf,.69)
        lens(dir*8.1+.45,.15,19.57,0x000000)
        lens(dir*15.55+.4,-8,5.76,0xf9faf9)
    end)
end
layer('Eyes',function()
    eye(112,1)
    eye(259,-1)
    breakpoint('Ivory, carbon and catchlights')
end)

layer('Stipple',function()
    for i=1,9600 do
        local x,y=round(3+355*rnd()),round(11+488*rnd())
        local skin=y<340 and math.abs(x-181)<headWidth(y)-4
        local angle=math.atan(y-62,x-182)+pi/2+(rnd()-.5)*1.6
        if y>=290 then
            for _,armPath in ipairs(arms) do
                local u,r=section(armPath,y)
                if u and math.abs(x-u)<r-3 then skin=true; angle=(x-u)/r*.65+(rnd()-.5) end
            end
        end
        if skin and (x-112)^2+(y-227)^2>46^2 and (x-259)^2+(y-227)^2>46^2 then
            local dx,dy=round(1.55*cos(angle)),round(1.55*sin(angle))
            local a=round((5+rnd()*8)*(y>320 and .73 or .94))
            local bend=rnd()>.5 and 1 or -1
            for j=-1,1 do
                local sy=y+j*dy+bend*j*j
                mist(x+j*dx,sy,3,0x324521,a)
                mist(x+j*dx,sy+2,3,0xe2ffcb,a+1)
            end
        end
    end
    -- Broken ridges follow the bend of the rubber, catching the skylight.
    for k,path in ipairs(arms) do
        for i=1,155 do
            local y=round(310+rnd()*(path[#path][1]-327))
            local x,r=section(path,y)
            local t=(rnd()-.5)*1.62
            x=round(x+t*r)
            local light=(k==4 and t>.04 and t<.58) or (k==3 and t<.08 and t>-.52)
            local a=light and 21 or 8
            for j=-2,2 do
                local h=round(y-t*j*.86-j*j*.16)
                mist(x+j,h,2,0x203319,8)
                mist(x+j,h+2,2,0xeaffc7,a)
            end
        end
    end
    for i=1,820 do
        local x,y=round(67+246*rnd()),round(35+297*rnd())
        if math.abs(x-181)<headWidth(y)-8 and (x-112)^2+(y-227)^2>47^2 and (x-259)^2+(y-227)^2>47^2 then
            local angle=math.atan(y-56,x-187)+pi/2+(rnd()-.5)*1.15
            for j=-2,2 do
                local u=round(x+j*cos(angle))
                local v=round(y+j*sin(angle)-j*j*.24)
                mist(u,v,2,0x384c22,9)
                mist(u,v+2,2,0xf2ffdc,18)
            end
        end
    end
    for i=1,380 do
        local x,y=round(128+145*rnd()),round(462+50*rnd())
        if (x>155 and x<198 and y>477) or (x>250 and y<510) then
            mist(x,y,2,0xe9ffcf,round(10+40*rnd()))
        end
    end
    breakpoint('Rubber grain')
end)

layer('Turned collar',function()
    block(0xe74001,{31,405,56,376,70,369,62,390,65,409,84,443,103,467,125,484,100,492,79,503,68,500,43,475,34,439})
    block(0xff6000,{293,364,308,369,330,394,353,435,358,493,328,511,309,516,291,482,300,451,306,418,303,383})
    glazes{{59,421,16,38,0xb72100,.92,-.45},{74,467,22,28,0xbd2500,.78,-.4},
        {326,434,18,52,0xff7b04,.85},{342,472,14,29,0xff9425,.9},{124,502,9,10,0xea4407,.83},
        {344,447,18,44,0xff982b,.95},{131,500,20,14,0xb42100,.82},
        {300,398,8,33,0x6d2207,.64},{58,399,9,26,0xad2705,.87}}
    arc(0xff6512,1,145,32,410,31,455,54,490,73,500)
    arc(0xfe5201,1,156,79,501,126,475,127,481,152,515)
    arc(0xff9a47,1,180,294,365,315,369,322,390,333,398)
    feather(0xdd4107,5,80,34,411,31,455,54,490,73,500)
    feather(0xff6206,6,45,39,409,42,457,61,476,77,493)
    feather(0x9b1c00,5,69,71,504,86,508,107,481,122,488)
    feather(0xed5110,4,62,80,500,122,476,129,481,152,512)
    feather(0x952300,5,60,64,377,46,412,90,449,104,469)
    feather(0xf57d2c,5,58,297,368,313,370,323,391,332,400)
    feather(0xfe780c,6,58,333,407,350,437,360,465,355,492)
    feather(0xe64302,5,56,303,421,302,445,298,468,288,482)
    feather(0xff7511,6,63,317,509,327,504,343,499,357,496)
    feather(0xf05404,6,52,353,501,334,507,325,507,316,511)
    glazes{{122,502,10,9,0xe84108,.78},{53,422,14,36,0xb92a01,.68},
        {311,465,18,43,0xff5401,.6},{344,450,17,29,0xff901b,.85}}
    breakpoint('Seams and button')
end)
