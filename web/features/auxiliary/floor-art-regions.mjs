// Pixel coordinates in the unlabelled illustrations, independent of saved
// scene positions. Each shape and its label share the same scale as the image.
function zone(points,x,y){
  const xs=points.map(p=>p[0]),ys=points.map(p=>p[1]);
  const l=Math.min(...xs),t=Math.min(...ys),w=Math.max(...xs)-l,h=Math.max(...ys)-t;
  return {points:points.map(([a,b])=>[(a-l)/w*100,(b-t)/h*100]),l,t,w,h,x,y};
}

function box(l,t,r,b,x,y,L=l,R=r){
  return zone([[l,t],[r,t],[R,b],[L,b]],x,y);
}

const detail={file:'detail',width:941,height:1672,regions:[
  box(90,96,329,317,212,202),
  box(215,322,825,1470,520,1245),
  box(490,105,817,310,648,249)
]};

const basement={file:'cables',width:1774,height:887,regions:[
  box(96,83,313,206,199,171,90,310),box(1463,83,1679,206,1569,171,1468,1684),
  zone([[1154,83],[1396,83],[1401,257],[1072,257],[1072,172],[1154,172]],1276,224),
  // Leave both sump grates and their captions outside the cable aisle hit area.
  zone([[87,276],[122,276],[122,377],[376,377],[376,276],[1408,276],
    [1408,377],[1644,377],[1644,276],[1687,276],[1701,486],[73,486]],887,403),
  box(112,494,245,778,176,555,100,239),
  box(567,494,689,778,628,555,559,688),
  box(995,494,1118,778,1058,555,994,1121),
  box(122,214,376,377,250,340),box(1408,214,1644,377,1515,340)
]};

// Fixed control-building illustrations. These image coordinates are unrelated
// to the engineering drawing and must never be used to locate a device.
function controlFloor(file,rooms){
  return {file,width:1672,height:941,template:true,
    regions:rooms.map(([name,points,x,y])=>({name,...zone(points,x,y)}))};
}

const ground=controlFloor('1F',[
  ["楼梯",[[148,84],[340,84],[325,422],[107,422]],214,395],
  ["值班室",[[346,84],[558,84],[553,438],[329,438]],446,362],
  ["通讯机房",[[561,84],[814,84],[814,441],[558,441]],684,362],
  ["主控室",[[820,82],[1548,82],[1581,542],[828,542]],1206,467],
  ["门厅",[[106,431],[321,431],[321,472],[816,472],[816,538],[475,538],[467,792],[63,792]],280,587],
  ["办公室",[[479,547],[917,547],[919,790],[467,790]],693,628],
  ["蓄电池室",[[923,547],[1244,547],[1252,790],[921,790]],1084,627],
  ["配电室",[[1248,547],[1580,547],[1610,790],[1256,790]],1425,619]
]);

const upper=controlFloor('2F',[
  ["楼梯",[[104,101],[300,101],[285,468],[68,468]],178,435],
  ["会议室",[[305,101],[612,101],[608,474],[289,474]],451,216],
  ["资料室",[[616,101],[813,101],[814,476],[611,476]],714,414],
  ["运行分析室",[[816,101],[1561,101],[1594,487],[819,487]],1207,442],
  ["休息室",[[270,580],[670,580],[672,796],[260,796]],475,645],
  ["卫生间",[[675,582],[1005,582],[1007,796],[676,796]],838,651],
  ["备品备件室",[[1010,581],[1589,581],[1612,794],[1009,794]],1301,636]
]);

export const floorArt={ground,upper,basement,detail};
