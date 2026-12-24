#!/bin/bash
# Submit slurm jobs one after another (pp_qos allows one job per user, 30 min
# each).  Usage: bash experiments/chain.sh "exp1 exp2" "exp3 exp4" ...
# Each argument becomes one job running run_experiments.py with those names.
cd "$(dirname "$0")/.." || exit 1
wait_idle() {
    while [ -n "$(squeue -h -u "$USER" 2>/dev/null)" ]; do sleep 20; done
}
for group in "$@"; do
    wait_idle
    tag=$(echo "$group" | tr ' ' '_')
    # shellcheck disable=SC2086  # SBATCH_EXTRA: e.g. "-x cmpt046" to avoid a broken node
    until sbatch -A pp -p class_nodes --gres=gpu:1 -c 12 --time=00:30:00 ${SBATCH_EXTRA:-} -J "exp_$tag" \
        -o "results/log_$tag.txt" --wrap "cd $PWD && python3 experiments/run_experiments.py $group"; do
        sleep 20
    done
    sleep 5
done
wait_idle
echo "all jobs finished"
