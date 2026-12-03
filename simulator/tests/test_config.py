import pytest

from machinaedge_sim.config import ConfigError, load_config


def test_defaults() -> None:
    config = load_config({})
    assert (config.modbus_port, config.control_port, config.seed) == (5020, 5021, None)


def test_reads_environment() -> None:
    config = load_config(
        {
            "MACHINAEDGE_SIM_PORT": "15020",
            "MACHINAEDGE_SIM_CONTROL_PORT": "15021",
            "MACHINAEDGE_SIM_SEED": "42",
        }
    )
    assert (config.modbus_port, config.control_port, config.seed) == (15020, 15021, 42)


@pytest.mark.parametrize(
    "env",
    [
        {"MACHINAEDGE_SIM_PORT": "abc"},
        {"MACHINAEDGE_SIM_PORT": "0"},
        {"MACHINAEDGE_SIM_PORT": "70000"},
        {"MACHINAEDGE_SIM_PORT": "5020", "MACHINAEDGE_SIM_CONTROL_PORT": "5020"},
        {"MACHINAEDGE_SIM_SEED": "x"},
        {"MACHINAEDGE_LOG_LEVEL": "loud"},
    ],
)
def test_invalid_environment_is_rejected(env: dict[str, str]) -> None:
    with pytest.raises(ConfigError):
        load_config(env)
