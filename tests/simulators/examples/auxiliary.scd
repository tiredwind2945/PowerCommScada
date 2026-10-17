<?xml version="1.0" encoding="UTF-8"?>
<SCL xmlns="http://www.iec.ch/61850/2003/SCL" version="2007" revision="B">
  <Header id="PowerComm auxiliary development simulator v1"/>
  <IED name="AUX_SIM" manufacturer="PowerComm development simulator">
    <AccessPoint name="S1"><Server>
      <LDevice inst="LD0" ldName="AUX_SIMLD0">
        <LN0 lnClass="LLN0" inst="" lnType="ln0">
          <DataSet name="auxiliary">
            <FCDA ldInst="LD0" lnClass="LLN0" doName="Smoke" daName="stVal" fc="ST"/>
            <FCDA ldInst="LD0" lnClass="LLN0" doName="Smoke" daName="q" fc="ST"/>
            <FCDA ldInst="LD0" lnClass="LLN0" doName="Smoke" daName="t" fc="ST"/>
            <FCDA ldInst="LD0" lnClass="LLN0" doName="Door" daName="stVal" fc="ST"/>
            <FCDA ldInst="LD0" lnClass="LLN0" doName="Door" daName="q" fc="ST"/>
            <FCDA ldInst="LD0" lnClass="LLN0" doName="Door" daName="t" fc="ST"/>
            <FCDA ldInst="LD0" lnClass="LLN0" doName="Water" daName="stVal" fc="ST"/>
            <FCDA ldInst="LD0" lnClass="LLN0" doName="Water" daName="q" fc="ST"/>
            <FCDA ldInst="LD0" lnClass="LLN0" doName="Water" daName="t" fc="ST"/>
            <FCDA ldInst="LD0" lnClass="LLN0" doName="Temperature" daName="mag.f" fc="MX"/>
            <FCDA ldInst="LD0" lnClass="LLN0" doName="Temperature" daName="q" fc="MX"/>
            <FCDA ldInst="LD0" lnClass="LLN0" doName="Temperature" daName="t" fc="MX"/>
            <FCDA ldInst="LD0" lnClass="LLN0" doName="Humidity" daName="mag.f" fc="MX"/>
            <FCDA ldInst="LD0" lnClass="LLN0" doName="Humidity" daName="q" fc="MX"/>
            <FCDA ldInst="LD0" lnClass="LLN0" doName="Humidity" daName="t" fc="MX"/>
            <FCDA ldInst="LD0" lnClass="LLN0" doName="Level" daName="mag.f" fc="MX"/>
            <FCDA ldInst="LD0" lnClass="LLN0" doName="Level" daName="q" fc="MX"/>
            <FCDA ldInst="LD0" lnClass="LLN0" doName="Level" daName="t" fc="MX"/>
          </DataSet>
          <ReportControl name="urcb01" rptID="AUX_REPORT_01" buffered="false" datSet="auxiliary" confRev="1" bufTime="0" intgPd="2000">
            <TrgOps dchg="true" qchg="true" gi="true" period="true"/>
            <OptFields seqNum="true" timeStamp="true" reasonCode="true" dataSet="true" dataRef="true" configRef="true"/>
            <RptEnabled max="1"/>
          </ReportControl>
          <ReportControl name="urcb02" rptID="AUX_REPORT_02" buffered="false" datSet="auxiliary" confRev="1" bufTime="0" intgPd="2000">
            <TrgOps dchg="true" qchg="true" gi="true" period="true"/>
            <OptFields seqNum="true" timeStamp="true" reasonCode="true" dataSet="true" dataRef="true" configRef="true"/>
            <RptEnabled max="1"/>
          </ReportControl>
          <ReportControl name="urcb03" rptID="AUX_REPORT_03" buffered="false" datSet="auxiliary" confRev="1" bufTime="0" intgPd="2000">
            <TrgOps dchg="true" qchg="true" gi="true" period="true"/>
            <OptFields seqNum="true" timeStamp="true" reasonCode="true" dataSet="true" dataRef="true" configRef="true"/>
            <RptEnabled max="1"/>
          </ReportControl>
          <ReportControl name="urcb04" rptID="AUX_REPORT_04" buffered="false" datSet="auxiliary" confRev="1" bufTime="0" intgPd="2000">
            <TrgOps dchg="true" qchg="true" gi="true" period="true"/>
            <OptFields seqNum="true" timeStamp="true" reasonCode="true" dataSet="true" dataRef="true" configRef="true"/>
            <RptEnabled max="1"/>
          </ReportControl>
        </LN0>
      </LDevice>
    </Server></AccessPoint>
  </IED>
  <DataTypeTemplates>
    <LNodeType id="ln0" lnClass="LLN0">
      <DO name="Smoke" type="sps"/>
      <DO name="Door" type="sps"/>
      <DO name="Water" type="sps"/>
      <DO name="Temperature" type="mv"/>
      <DO name="Humidity" type="mv"/>
      <DO name="Level" type="mv"/>
    </LNodeType>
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
