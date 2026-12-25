<?xml version="1.0" encoding="UTF-8"?>
<G w="480" h="280" bgc="241,245,249">
  <Layer name="静态标注">
    <Text x="25" y="25" fs="18" ts="示意出线" tfr="rotate(0) scale(1.25,1.1)" lc="26,54,92"/>
    <Other x="25" y="80" devref="#示例.qt.icn.g:示例" />
    <Protect x="105" y="80" devref="#A_继保信号.bh.icn.g:A_继保信号" lc="88,100,138"/>
    <poke x="24" y="130" w="130" h="32" ahref="retired-page"/>
    <image x="24" y="180" w="130" h="68" ahref="retired-picture"/>
  </Layer>
  <Layer name="出线与接点">
    <ConnectLine id="11" d="250,100 250,155" link="0,0,10;1,0,12" lc="65,86,124" lw="3"/>
    <EnergyConsumer id="12" d="250,155 250,240" link="0,1,11" node_area="0,1,11" lc="65,86,124" lw="3"/>
    <CBreaker id="10" x="230" y="100" w="40" h="64" tfr="rotate(0) scale(1,-1)" node_area="0,0,11"/>
    <DText x="290" y="120" fs="20" ts="retired-value" keyid="retired-point"/>
  </Layer>
</G>
