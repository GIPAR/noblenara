# Dados para Construção do PID (`PID-2026.2`)

Esta pasta reúne todos os **123 arquivos `.csv`** brutos e processados coletados ao longo do desenvolvimento, identificação, validação experimental do controlador PI discreto (IMC 330) e ajuste da frenagem em Curva-S da cadeira NARA (`48 MB` no total).

## Estrutura das Coletas

| Subpasta | Data | Arquivos (`.csv`) | Descrição e principais arquivos |
|---|---|---:|---|
| [`01_identificacao_20261215/`](./01_identificacao_20261215) | 15/12/2026 | 86 | Diagnóstico de encoders, curvas estáticas e ensaios de bancada usados na identificação Hammerstein da planta. Destaques: `bancada_20261215_184821_pt3ch1g_/rodas_20vel_ensaio.csv` e `bancada_20261215_190202_regime_e_re/rodas_regime_e_re.csv`. |
| [`02_validacao_imc330_20261216/`](./02_validacao_imc330_20261216) | 16/12/2026 | 27 | Validação experimental do PI IMC 330 embarcado na ESP32 (`bancada_20261216_*/`, incluindo `rodas_imc330_20vel.csv`, `rodas_imc330_regime_e_re.csv` e `rodas_imc330_escada.csv`) e registros de teste dos encoders e pulso inicial em `testes_encoders_e_pulso/`. |
| [`03_frenagem_scurve_20261217/`](./03_frenagem_scurve_20261217) | 17/12/2026 | 10 | Ensaios de parada suave / Curva-S com telemetria das rodas (`rodas_frenagem.csv`) e IMU (`imu_frenagem.csv`) em `0,20`, `0,70` e `1,00 m/s` (`frenagem_20261217_s*` e `frenagem_20261217_v2_*`). |

Para detalhes do firmware da ESP32, ganhos adotados e perfilador de movimento, consulte [`doc/Documentos/controle_pi_esp32.md`](../../doc/Documentos/controle_pi_esp32.md).
