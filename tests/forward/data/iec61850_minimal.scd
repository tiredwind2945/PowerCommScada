<?xml version="1.0" encoding="UTF-8"?>
<SCL xmlns="http://www.iec.ch/61850/2003/SCL" version="2007" revision="B">
  <Header id="Forwarder IEC61850 acceptance"/>
  <IED name="IED1" manufacturer="PowerComm test fixture">
    <AccessPoint name="S1"><Server>
      <LDevice inst="LD0" ldName="FUNCTIONAL_LD">
        <LN0 lnClass="LLN0" inst="" lnType="ln0">
          <DataSet name="ds">
            <FCDA ldInst="LD0" lnClass="LLN0" doName="Mod" daName="stVal" fc="ST"/>
            <FCDA ldInst="LD0" lnClass="LLN0" doName="Mod" daName="q" fc="ST"/>
            <FCDA ldInst="LD0" lnClass="LLN0" doName="Mod" daName="t" fc="ST"/>
            <FCDA ldInst="LD0" lnClass="LLN0" doName="AnIn" daName="mag.f" fc="MX"/>
            <FCDA ldInst="LD0" lnClass="LLN0" doName="AnIn" daName="q" fc="MX"/>
            <FCDA ldInst="LD0" lnClass="LLN0" doName="AnIn" daName="t" fc="MX"/>
          </DataSet>
          <ReportControl name="urcb" rptID="R1" buffered="false" datSet="ds" confRev="1" bufTime="0" intgPd="1000">
            <TrgOps dchg="true" qchg="true" gi="true" period="true"/>
            <OptFields seqNum="true" timeStamp="true" reasonCode="true" dataSet="true" dataRef="true" configRef="true"/>
            <RptEnabled max="1"/>
          </ReportControl>
        </LN0>
      </LDevice>
    </Server></AccessPoint>
  </IED>
  <DataTypeTemplates>
    <LNodeType id="ln0" lnClass="LLN0"><DO name="Mod" type="sps"/><DO name="AnIn" type="mv"/></LNodeType>
    <DOType id="sps" cdc="SPS">
      <DA name="stVal" bType="BOOLEAN" fc="ST" dchg="true"/>
      <DA name="q" bType="Quality" fc="ST" qchg="true"/>
      <DA name="t" bType="Timestamp" fc="ST"/>
    </DOType>
    <DOType id="mv" cdc="MV">
      <DA name="mag" bType="Struct" type="analog" fc="MX" dchg="true"/>
      <DA name="q" bType="Quality" fc="MX" qchg="true"/>
      <DA name="t" bType="Timestamp" fc="MX"/>
    </DOType>
    <DAType id="analog"><BDA name="f" bType="FLOAT32"/></DAType>
  </DataTypeTemplates>
</SCL>
