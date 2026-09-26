#pragma once
namespace {

bool certificate(const QString &directory, const QString &name)
{
    QProcess process;
    process.setWorkingDirectory(directory);
    process.start(QStringLiteral("openssl"), {
        QStringLiteral("req"), QStringLiteral("-x509"),
        QStringLiteral("-newkey"), QStringLiteral("rsa:2048"),
        QStringLiteral("-nodes"), QStringLiteral("-days"), QStringLiteral("1"),
        QStringLiteral("-keyout"), name + QStringLiteral(".key"),
        QStringLiteral("-out"), name + QStringLiteral(".crt"),
        QStringLiteral("-subj"), QStringLiteral("/CN=") + name,
        QStringLiteral("-addext"), QStringLiteral("subjectAltName=DNS:localhost"),
    });
    return process.waitForFinished(10000) && process.exitCode() == 0;
}

QByteArray runtimeModel(quint16 port, quint8 type = 1, int count = 1)
{
    using namespace PowerComm::App;
    ProjectModel model;
    ChannelDefinition channel;
    channel.id = {QStringLiteral("input")};
    channel.name = QStringLiteral("isolated IEC104 source");
    channel.protocol = ProtocolKind::Iec104;
    channel.role = ChannelRole::Client;
    Iec104ClientConfig config;
    config.remoteAddress = QStringLiteral("127.0.0.1");
    config.port = port;
    config.autoReconnect = true;
    config.reconnectIntervalMs = 100;
    config.automaticGeneralInterrogation = false;
    config.stationTimeZone = QByteArrayLiteral("UTC");
    channel.config = config;
    model.channels = {channel};
    for(int i=1;i<=count;++i) {
        const QString point=QStringLiteral("point-%1").arg(i);
        const QString binding=QStringLiteral("binding-%1").arg(i);
        model.points.push_back({{point},point,{},PointKind::Status,ValueType::Boolean,{}});
        model.bindings.push_back({{binding},{point},{QStringLiteral("input")},BindingMode::DataInput,
            Iec104Address{quint32(1000+i),type},true});
    }
    const auto encoded = ProjectModelJsonCodec::encode(model);
    return encoded ? encoded.value() : QByteArray{};
}

} // namespace
